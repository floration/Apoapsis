#include <cstring>

#include "core/core_log.h"
#include "platform/win32_files.h"
#include "render/vk_renderer.h"

#define VK_CHECK(call)                                                       \
    do {                                                                     \
        VkResult vk_check_result_ = (call);                                  \
        if (vk_check_result_ != VK_SUCCESS) {                                \
            LOGE("Vulkan call failed (%d): %s", (int)vk_check_result_, #call); \
            return false;                                                    \
        }                                                                    \
    } while (0)

static const wchar_t* g_shader_files[SHADER_COUNT] = {
    L"mesh.vert.spv", L"mesh.frag.spv", L"line.vert.spv", L"line.frag.spv", L"text.vert.spv", L"text.frag.spv",
    L"sky.vert.spv",  L"sky.frag.spv",  L"atmo.frag.spv", L"shadow.vert.spv",
    L"post.vert.spv", L"bloom_down.frag.spv", L"bloom_up.frag.spv", L"composite.frag.spv",
};

#define HDR_TEXTURE_SLOT 2
#define BLOOM_TEXTURE_SLOT 3  // ..3 + BLOOM_LEVELS - 1

struct PostPush {
    u32 src, src2;
    f32 texel_x, texel_y;
    f32 params[4];
};

// Sun shadow map: one orthographic map centred on the camera (levels are small; cascades later
// if bigger levels need them).
#define SHADOW_SIZE 2048
#define SHADOW_HALF_EXTENT 70.0f   // metres covered each side of the camera
#define SHADOW_DEPTH_RANGE 400.0f
#define SHADOW_TEXTURE_SLOT 1

struct FrameUniforms {
    mat4 view_proj;
    mat4 inv_view_proj;
    mat4 light_view_proj;
    vec4 camera_pos;
    vec4 sun_dir;
    vec4 sun_color;
    vec4 ambient;
    vec4 sky_up;
    vec4 shadow;
};

struct MeshPush {
    mat4 model;
    vec4 color;
};

struct TextPush {
    f32 screen_w, screen_h;
    u32 texture;
    u32 pad;
};

struct MeshVertex {
    f32 px, py, pz;
    f32 nx, ny, nz;
};

const char* renderer_present_mode_name(VkPresentModeKHR mode) {
    switch (mode) {
        case VK_PRESENT_MODE_FIFO_KHR: return "FIFO (vsync)";
        case VK_PRESENT_MODE_MAILBOX_KHR: return "MAILBOX";
        case VK_PRESENT_MODE_IMMEDIATE_KHR: return "IMMEDIATE";
        case VK_PRESENT_MODE_FIFO_RELAXED_KHR: return "FIFO_RELAXED";
        default: return "?";
    }
}

// ---------------------------------------------------------------------------------------------
// Validation

static VKAPI_ATTR VkBool32 VKAPI_CALL debug_callback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                                     VkDebugUtilsMessageTypeFlagsEXT types,
                                                     const VkDebugUtilsMessengerCallbackDataEXT* data, void* user) {
    Renderer* r = (Renderer*)user;
    if (!(types & VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT)) {
        // Loader / driver chatter (e.g. a stale third-party layer manifest) is not a validation
        // error in our code: log it, but keep it out of the validation counters.
        if (severity & (VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT))
            LOGI("[vulkan loader] %s", data->pMessage);
        return VK_FALSE;
    }
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        if (r) InterlockedIncrement(&r->validation_errors);
        LOGE("[vulkan] %s", data->pMessage);
    } else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        if (r) InterlockedIncrement(&r->validation_warnings);
        LOGW("[vulkan] %s", data->pMessage);
    }
    return VK_FALSE;
}

static bool has_layer(const char* name) {
    VkLayerProperties layers[64];
    u32 count = ARRAY_COUNT(layers);
    if (vkEnumerateInstanceLayerProperties(&count, layers) < 0) return false;
    for (u32 i = 0; i < count; ++i)
        if (strcmp(layers[i].layerName, name) == 0) return true;
    return false;
}

static bool has_instance_extension(const char* layer, const char* name) {
    VkExtensionProperties exts[256];
    u32 count = ARRAY_COUNT(exts);
    if (vkEnumerateInstanceExtensionProperties(layer, &count, exts) < 0) return false;
    for (u32 i = 0; i < count; ++i)
        if (strcmp(exts[i].extensionName, name) == 0) return true;
    return false;
}

// ---------------------------------------------------------------------------------------------
// Instance and device

static bool create_instance(Renderer* r, bool want_validation) {
    const char* validation_layer = "VK_LAYER_KHRONOS_validation";
    r->validation = want_validation && has_layer(validation_layer);
    if (want_validation && !r->validation)
        LOGW("Vulkan validation requested but VK_LAYER_KHRONOS_validation is not installed");
    bool debug_utils = r->validation && has_instance_extension(nullptr, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    bool layer_settings = r->validation && has_instance_extension(validation_layer, VK_EXT_LAYER_SETTINGS_EXTENSION_NAME);

    const char* extensions[4];
    u32 ext_count = 0;
    extensions[ext_count++] = VK_KHR_SURFACE_EXTENSION_NAME;
    extensions[ext_count++] = VK_KHR_WIN32_SURFACE_EXTENSION_NAME;
    if (debug_utils) extensions[ext_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    if (layer_settings) extensions[ext_count++] = VK_EXT_LAYER_SETTINGS_EXTENSION_NAME;

    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "Apoapsis";
    app.applicationVersion = 1;
    app.pEngineName = "Apoapsis";
    app.engineVersion = 1;
    app.apiVersion = VK_API_VERSION_1_3;

    VkDebugUtilsMessengerCreateInfoEXT messenger_info = {VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
    messenger_info.messageSeverity =
        VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    messenger_info.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                                 VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                 VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    messenger_info.pfnUserCallback = debug_callback;
    messenger_info.pUserData = r;

    // Turn on synchronization validation as well as the core checks.
    VkBool32 enable = VK_TRUE;
    VkLayerSettingEXT settings[1] = {{validation_layer, "validate_sync", VK_LAYER_SETTING_TYPE_BOOL32_EXT, 1, &enable}};
    VkLayerSettingsCreateInfoEXT settings_info = {VK_STRUCTURE_TYPE_LAYER_SETTINGS_CREATE_INFO_EXT};
    settings_info.settingCount = 1;
    settings_info.pSettings = settings;

    VkInstanceCreateInfo info = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo = &app;
    info.enabledExtensionCount = ext_count;
    info.ppEnabledExtensionNames = extensions;
    if (r->validation) {
        info.enabledLayerCount = 1;
        info.ppEnabledLayerNames = &validation_layer;
    }
    const void* chain = nullptr;
    if (debug_utils) {
        messenger_info.pNext = chain;
        chain = &messenger_info;
    }
    if (layer_settings) {
        settings_info.pNext = chain;
        chain = &settings_info;
    }
    info.pNext = chain;
    VK_CHECK(vkCreateInstance(&info, nullptr, &r->instance));

    if (debug_utils) {
        messenger_info.pNext = nullptr;
        auto create_messenger = (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(
            r->instance, "vkCreateDebugUtilsMessengerEXT");
        if (create_messenger) create_messenger(r->instance, &messenger_info, nullptr, &r->messenger);
    }
    LOGI("Vulkan instance created (validation %s%s)", r->validation ? "on" : "off",
         layer_settings ? ", sync validation on" : "");
    return true;
}

static bool pick_device(Renderer* r) {
    VkPhysicalDevice devices[16];
    u32 count = ARRAY_COUNT(devices);
    VK_CHECK(vkEnumeratePhysicalDevices(r->instance, &count, devices) < 0 ? VK_ERROR_INITIALIZATION_FAILED
                                                                          : VK_SUCCESS);
    i32 best_score = -1;
    for (u32 d = 0; d < count; ++d) {
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(devices[d], &props);
        if (props.apiVersion < VK_API_VERSION_1_3) continue;

        VkPhysicalDeviceVulkan13Features f13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        VkPhysicalDeviceVulkan12Features f12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        f12.pNext = &f13;
        VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        f2.pNext = &f12;
        vkGetPhysicalDeviceFeatures2(devices[d], &f2);
        if (!f13.dynamicRendering || !f13.synchronization2 || !f12.descriptorBindingPartiallyBound ||
            !f2.features.shaderSampledImageArrayDynamicIndexing)
            continue;

        bool has_swapchain = false;
        VkExtensionProperties exts[512];
        u32 ext_count = ARRAY_COUNT(exts);
        vkEnumerateDeviceExtensionProperties(devices[d], nullptr, &ext_count, exts);
        for (u32 i = 0; i < ext_count; ++i)
            if (strcmp(exts[i].extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0) has_swapchain = true;
        if (!has_swapchain) continue;

        VkQueueFamilyProperties families[16];
        u32 family_count = ARRAY_COUNT(families);
        vkGetPhysicalDeviceQueueFamilyProperties(devices[d], &family_count, families);
        u32 family = UINT32_MAX;
        for (u32 i = 0; i < family_count; ++i) {
            VkBool32 present = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(devices[d], i, r->surface, &present);
            if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present) {
                family = i;
                break;
            }
        }
        if (family == UINT32_MAX) continue;

        i32 score = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 1000
                    : props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 100
                                                                                   : 1;
        if (score > best_score) {
            best_score = score;
            r->phys = devices[d];
            r->phys_props = props;
            r->queue_family = family;
        }
    }
    if (best_score < 0) {
        LOGE("No GPU supports Vulkan 1.3 with dynamic rendering, synchronization2 and descriptor indexing");
        return false;
    }
    LOGI("GPU: %s (driver 0x%x, Vulkan %u.%u.%u)", r->phys_props.deviceName, r->phys_props.driverVersion,
         VK_API_VERSION_MAJOR(r->phys_props.apiVersion), VK_API_VERSION_MINOR(r->phys_props.apiVersion),
         VK_API_VERSION_PATCH(r->phys_props.apiVersion));
    return true;
}

static bool create_device(Renderer* r) {
    f32 priority = 1.0f;
    VkDeviceQueueCreateInfo queue = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queue.queueFamilyIndex = r->queue_family;
    queue.queueCount = 1;
    queue.pQueuePriorities = &priority;

    VkPhysicalDeviceVulkan13Features f13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    f13.dynamicRendering = VK_TRUE;
    f13.synchronization2 = VK_TRUE;
    VkPhysicalDeviceVulkan12Features f12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    f12.pNext = &f13;
    f12.descriptorBindingPartiallyBound = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    f2.pNext = &f12;
    f2.features.shaderSampledImageArrayDynamicIndexing = VK_TRUE;

    const char* extensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo info = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    info.pNext = &f2;
    info.queueCreateInfoCount = 1;
    info.pQueueCreateInfos = &queue;
    info.enabledExtensionCount = ARRAY_COUNT(extensions);
    info.ppEnabledExtensionNames = extensions;
    VK_CHECK(vkCreateDevice(r->phys, &info, nullptr, &r->device));
    vkGetDeviceQueue(r->device, r->queue_family, 0, &r->queue);
    return true;
}

// ---------------------------------------------------------------------------------------------
// Swapchain and attachments

static void destroy_swapchain_resources(Renderer* r) {
    for (u32 i = 0; i < r->image_count; ++i) {
        if (r->image_views[i]) vkDestroyImageView(r->device, r->image_views[i], nullptr);
        if (r->render_done[i]) vkDestroySemaphore(r->device, r->render_done[i], nullptr);
        r->image_views[i] = VK_NULL_HANDLE;
        r->render_done[i] = VK_NULL_HANDLE;
    }
    r->image_count = 0;
    gpu_destroy_image(&r->mem, &r->color_msaa);
    gpu_destroy_image(&r->mem, &r->depth);
    gpu_destroy_image(&r->mem, &r->hdr);
    for (u32 i = 0; i < BLOOM_LEVELS; ++i) gpu_destroy_image(&r->mem, &r->bloom[i]);
    r->bloom_count = 0;
}

static void write_texture_slot(Renderer* r, u32 slot, VkImageView view) {
    for (u32 i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
        if (!r->frames[i].set) continue;
        VkDescriptorImageInfo image = {r->sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = r->frames[i].set;
        write.dstBinding = 1;
        write.dstArrayElement = slot;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &image;
        vkUpdateDescriptorSets(r->device, 1, &write, 0, nullptr);
    }
}

// The HDR target and bloom chain go into the bindless table at fixed slots.
static void write_post_descriptors(Renderer* r) {
    if (!r->hdr.view) return;
    write_texture_slot(r, HDR_TEXTURE_SLOT, r->hdr.view);
    for (u32 i = 0; i < r->bloom_count; ++i) write_texture_slot(r, BLOOM_TEXTURE_SLOT + i, r->bloom[i].view);
}

// The surface format is chosen once, before the first swapchain, so pipelines can be built
// even when the window starts minimised.
static bool choose_surface_format(Renderer* r) {
    VkSurfaceFormatKHR formats[64];
    u32 format_count = ARRAY_COUNT(formats);
    if (vkGetPhysicalDeviceSurfaceFormatsKHR(r->phys, r->surface, &format_count, formats) < 0 || format_count == 0)
        return false;
    VkSurfaceFormatKHR chosen = formats[0];
    for (u32 i = 0; i < format_count; ++i) {
        if ((formats[i].format == VK_FORMAT_B8G8R8A8_SRGB || formats[i].format == VK_FORMAT_R8G8B8A8_SRGB) &&
            formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            chosen = formats[i];
            break;
        }
    }
    r->swap_format = chosen.format;
    r->swap_color_space = chosen.colorSpace;
    return true;
}

static bool create_swapchain(Renderer* r, u32 width, u32 height) {
    vkDeviceWaitIdle(r->device);
    destroy_swapchain_resources(r);

    VkSurfaceCapabilitiesKHR caps;
    VK_CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(r->phys, r->surface, &caps));
    VkExtent2D extent = caps.currentExtent;
    if (extent.width == UINT32_MAX) {
        extent.width = width < caps.minImageExtent.width ? caps.minImageExtent.width
                       : width > caps.maxImageExtent.width ? caps.maxImageExtent.width
                                                           : width;
        extent.height = height < caps.minImageExtent.height ? caps.minImageExtent.height
                        : height > caps.maxImageExtent.height ? caps.maxImageExtent.height
                                                              : height;
    }
    if (extent.width == 0 || extent.height == 0) return false;  // minimised


    VkPresentModeKHR modes[16];
    u32 mode_count = ARRAY_COUNT(modes);
    vkGetPhysicalDeviceSurfacePresentModesKHR(r->phys, r->surface, &mode_count, modes);
    // FIFO is always supported; fall back to it if the wanted mode is not.
    VkPresentModeKHR present = VK_PRESENT_MODE_FIFO_KHR;
    for (u32 i = 0; i < mode_count; ++i)
        if (modes[i] == r->wanted_present_mode) present = r->wanted_present_mode;

    // Three images so the CPU can acquire the next one while the GPU still draws the last (the pacer,
    // not the swapchain, keeps frames from queueing). Mailbox would need three too.
    u32 image_count = 3;
    if (image_count < caps.minImageCount) image_count = caps.minImageCount;
    if (caps.maxImageCount && image_count > caps.maxImageCount) image_count = caps.maxImageCount;
    if (image_count > MAX_SWAPCHAIN_IMAGES) image_count = MAX_SWAPCHAIN_IMAGES;

    VkSwapchainCreateInfoKHR info = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    info.surface = r->surface;
    info.minImageCount = image_count;
    info.imageFormat = r->swap_format;
    info.imageColorSpace = r->swap_color_space;
    info.imageExtent = extent;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) info.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    r->swap_can_copy = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = caps.currentTransform;
    info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    info.presentMode = present;
    info.clipped = VK_TRUE;
    info.oldSwapchain = r->swapchain;
    VkSwapchainKHR new_swapchain;
    VK_CHECK(vkCreateSwapchainKHR(r->device, &info, nullptr, &new_swapchain));
    if (r->swapchain) vkDestroySwapchainKHR(r->device, r->swapchain, nullptr);
    r->swapchain = new_swapchain;
    r->extent = extent;
    r->present_mode = present;

    r->image_count = MAX_SWAPCHAIN_IMAGES;
    VK_CHECK(vkGetSwapchainImagesKHR(r->device, r->swapchain, &r->image_count, r->images));
    for (u32 i = 0; i < r->image_count; ++i) {
        VkImageViewCreateInfo view = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = r->images[i];
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = r->swap_format;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VK_CHECK(vkCreateImageView(r->device, &view, nullptr, &r->image_views[i]));
        VkSemaphoreCreateInfo sem = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VK_CHECK(vkCreateSemaphore(r->device, &sem, nullptr, &r->render_done[i]));
    }

    // The scene renders to an HDR target (resolved from MSAA), then bloom and the tonemap write the swapchain.
    if (!gpu_create_image(&r->mem, extent.width, extent.height, r->hdr_format,
                          VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_SAMPLE_COUNT_1_BIT,
                          VK_IMAGE_ASPECT_COLOR_BIT, &r->hdr))
        return false;
    r->bloom_count = 0;
    for (u32 i = 0; i < BLOOM_LEVELS; ++i) {
        u32 w = extent.width >> (i + 1), h = extent.height >> (i + 1);
        if (w < 8 || h < 8) break;
        if (!gpu_create_image(&r->mem, w, h, r->hdr_format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                              VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &r->bloom[i]))
            return false;
        r->bloom_count = i + 1;
    }
    write_post_descriptors(r);
    if (r->samples != VK_SAMPLE_COUNT_1_BIT) {
        if (!gpu_create_image(&r->mem, extent.width, extent.height, r->hdr_format,
                              VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT, r->samples,
                              VK_IMAGE_ASPECT_COLOR_BIT, &r->color_msaa))
            return false;
    }
    if (!gpu_create_image(&r->mem, extent.width, extent.height, r->depth_format,
                          VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT,
                          r->samples, VK_IMAGE_ASPECT_DEPTH_BIT, &r->depth))
        return false;

    r->swapchain_dirty = false;
    LOGI("Swapchain %ux%u, %u images, %s, %ux MSAA", extent.width, extent.height, r->image_count,
         renderer_present_mode_name(present), (u32)r->samples);
    return true;
}

// ---------------------------------------------------------------------------------------------
// Pipelines

static VkShaderModule load_shader(Renderer* r, const wchar_t* name) {
    wchar_t path[MAX_PATH];
    wsprintfW(path, L"%s\\%s", r->shader_dir, name);
    ArenaMark mark = arena_mark(&r->scratch);
    FileData file;
    VkShaderModule module = VK_NULL_HANDLE;
    if (win32_read_file(&r->scratch, path, &file) && file.size >= 4 && (file.size % 4) == 0) {
        VkShaderModuleCreateInfo info = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        info.codeSize = (size_t)file.size;
        info.pCode = (const u32*)file.data;
        if (vkCreateShaderModule(r->device, &info, nullptr, &module) != VK_SUCCESS) module = VK_NULL_HANDLE;
    }
    if (!module) LOGE("Could not load shader %ls", path);
    arena_reset_to(&r->scratch, mark);
    return module;
}

struct PipelineDesc {
    const wchar_t* vert;
    const wchar_t* frag;
    const VkVertexInputBindingDescription* binding;
    const VkVertexInputAttributeDescription* attributes;
    u32 attribute_count;
    VkPrimitiveTopology topology;
    VkCullModeFlags cull;
    bool depth_test;
    bool depth_write;
    u32 blend;  // 0 none, 1 alpha, 2 additive
    VkFormat format;               // colour target; 0 = the HDR scene format
    VkSampleCountFlagBits samples; // 0 = the scene's MSAA count
    bool no_depth;                 // no depth attachment (post passes, the HUD)
};

static VkPipeline create_pipeline(Renderer* r, const PipelineDesc& d) {
    VkShaderModule vs = load_shader(r, d.vert);
    VkShaderModule fs = load_shader(r, d.frag);
    VkPipeline pipeline = VK_NULL_HANDLE;
    if (vs && fs) {
        VkPipelineShaderStageCreateInfo stages[2] = {};
        stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vs;
        stages[0].pName = "main";
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = fs;
        stages[1].pName = "main";

        VkPipelineVertexInputStateCreateInfo vertex = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vertex.vertexBindingDescriptionCount = d.binding ? 1 : 0;
        vertex.pVertexBindingDescriptions = d.binding;
        vertex.vertexAttributeDescriptionCount = d.attribute_count;
        vertex.pVertexAttributeDescriptions = d.attributes;

        VkPipelineInputAssemblyStateCreateInfo assembly = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        assembly.topology = d.topology;

        VkPipelineViewportStateCreateInfo viewport = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport.viewportCount = 1;
        viewport.scissorCount = 1;

        VkPipelineRasterizationStateCreateInfo raster = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        raster.polygonMode = VK_POLYGON_MODE_FILL;
        raster.cullMode = d.cull;
        raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        raster.lineWidth = 1.0f;

        VkPipelineMultisampleStateCreateInfo msaa = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        msaa.rasterizationSamples = d.samples ? d.samples : r->samples;

        VkPipelineDepthStencilStateCreateInfo depth = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        depth.depthTestEnable = d.depth_test ? VK_TRUE : VK_FALSE;
        depth.depthWriteEnable = d.depth_write ? VK_TRUE : VK_FALSE;
        depth.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;  // reverse-Z

        VkPipelineColorBlendAttachmentState attachment = {};
        attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                                    VK_COLOR_COMPONENT_A_BIT;
        if (d.blend) {
            attachment.blendEnable = VK_TRUE;
            attachment.srcColorBlendFactor = d.blend == 2 ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_SRC_ALPHA;
            attachment.dstColorBlendFactor = d.blend == 2 ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            attachment.colorBlendOp = VK_BLEND_OP_ADD;
            attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            attachment.dstAlphaBlendFactor = d.blend == 2 ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            attachment.alphaBlendOp = VK_BLEND_OP_ADD;
        }
        VkPipelineColorBlendStateCreateInfo blend = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        blend.attachmentCount = 1;
        blend.pAttachments = &attachment;

        VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamic.dynamicStateCount = ARRAY_COUNT(dynamic_states);
        dynamic.pDynamicStates = dynamic_states;

        VkPipelineRenderingCreateInfo rendering = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
        rendering.colorAttachmentCount = 1;
        VkFormat color_format = d.format ? d.format : r->hdr_format;
        rendering.pColorAttachmentFormats = &color_format;
        rendering.depthAttachmentFormat = d.no_depth ? VK_FORMAT_UNDEFINED : r->depth_format;

        VkGraphicsPipelineCreateInfo info = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        info.pNext = &rendering;
        info.stageCount = 2;
        info.pStages = stages;
        info.pVertexInputState = &vertex;
        info.pInputAssemblyState = &assembly;
        info.pViewportState = &viewport;
        info.pRasterizationState = &raster;
        info.pMultisampleState = &msaa;
        info.pDepthStencilState = &depth;
        info.pColorBlendState = &blend;
        info.pDynamicState = &dynamic;
        info.layout = r->pipeline_layout;
        if (vkCreateGraphicsPipelines(r->device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline) != VK_SUCCESS)
            pipeline = VK_NULL_HANDLE;
    }
    if (vs) vkDestroyShaderModule(r->device, vs, nullptr);
    if (fs) vkDestroyShaderModule(r->device, fs, nullptr);
    return pipeline;
}

// Orthographic sun view centred on `center`, snapped to whole shadow texels so the shadows do
// not shimmer as the camera moves.
static mat4 shadow_matrix(vec3 center, vec3 sun_dir) {
    quat rot = quat_from_to(V3(0, 0, -1), -sun_dir);
    f32 texel = 2.0f * SHADOW_HALF_EXTENT / SHADOW_SIZE;
    vec3 local = quat_rotate(quat_conjugate(rot), center);
    local.x = std::floor(local.x / texel) * texel;
    local.y = std::floor(local.y / texel) * texel;
    vec3 snapped = quat_rotate(rot, local);
    mat4 view = mat4_view(snapped + sun_dir * (SHADOW_DEPTH_RANGE * 0.5f), rot);
    mat4 proj = {};
    proj.m[0] = 1.0f / SHADOW_HALF_EXTENT;
    proj.m[5] = -1.0f / SHADOW_HALF_EXTENT;  // Vulkan clip y points down
    proj.m[10] = -1.0f / SHADOW_DEPTH_RANGE;  // view z 0..-range -> depth 0..1
    proj.m[15] = 1.0f;
    return proj * view;
}

static VkPipeline create_shadow_pipeline(Renderer* r, const VkVertexInputBindingDescription* binding,
                                         const VkVertexInputAttributeDescription* attrs, u32 attr_count) {
    VkShaderModule vs = load_shader(r, L"shadow.vert.spv");
    if (!vs) return VK_NULL_HANDLE;
    VkPipelineShaderStageCreateInfo stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    stage.stage = VK_SHADER_STAGE_VERTEX_BIT;
    stage.module = vs;
    stage.pName = "main";
    VkPipelineVertexInputStateCreateInfo vertex = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vertex.vertexBindingDescriptionCount = 1;
    vertex.pVertexBindingDescriptions = binding;
    vertex.vertexAttributeDescriptionCount = attr_count;
    vertex.pVertexAttributeDescriptions = attrs;
    VkPipelineInputAssemblyStateCreateInfo assembly = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1.0f;
    raster.depthClampEnable = VK_FALSE;
    raster.depthBiasEnable = VK_TRUE;
    raster.depthBiasConstantFactor = 1.25f;
    raster.depthBiasSlopeFactor = 1.75f;
    VkPipelineMultisampleStateCreateInfo msaa = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    msaa.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth.depthTestEnable = VK_TRUE;
    depth.depthWriteEnable = VK_TRUE;
    depth.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;  // ordinary depth here: near 0, far 1
    VkPipelineColorBlendStateCreateInfo blend = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = ARRAY_COUNT(dynamic_states);
    dynamic.pDynamicStates = dynamic_states;
    VkPipelineRenderingCreateInfo rendering = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.depthAttachmentFormat = VK_FORMAT_D32_SFLOAT;
    VkGraphicsPipelineCreateInfo info = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.pNext = &rendering;
    info.stageCount = 1;
    info.pStages = &stage;
    info.pVertexInputState = &vertex;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &msaa;
    info.pDepthStencilState = &depth;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = r->pipeline_layout;
    VkPipeline pipeline = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(r->device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline) != VK_SUCCESS)
        pipeline = VK_NULL_HANDLE;
    vkDestroyShaderModule(r->device, vs, nullptr);
    return pipeline;
}

static bool create_shadow_map(Renderer* r) {
    if (!gpu_create_image(&r->mem, SHADOW_SIZE, SHADOW_SIZE, VK_FORMAT_D32_SFLOAT,
                          VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_SAMPLE_COUNT_1_BIT,
                          VK_IMAGE_ASPECT_DEPTH_BIT, &r->shadow_map))
        return false;
    VkSamplerCreateInfo s = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    s.magFilter = s.minFilter = VK_FILTER_NEAREST;
    s.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    s.addressModeU = s.addressModeV = s.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    s.maxLod = 0.0f;
    VK_CHECK(vkCreateSampler(r->device, &s, nullptr, &r->shadow_sampler));
    for (u32 i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
        VkDescriptorImageInfo image = {r->shadow_sampler, r->shadow_map.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = r->frames[i].set;
        write.dstBinding = 1;
        write.dstArrayElement = SHADOW_TEXTURE_SLOT;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &image;
        vkUpdateDescriptorSets(r->device, 1, &write, 0, nullptr);
    }
    return true;
}

static bool build_pipelines(Renderer* r) {
    VkVertexInputBindingDescription mesh_binding = {0, sizeof(MeshVertex), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription mesh_attrs[] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},
        {1, 0, VK_FORMAT_R32G32B32_SFLOAT, 12},
    };
    VkVertexInputBindingDescription line_binding = {0, sizeof(LineVertex), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription line_attrs[] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},
        {1, 0, VK_FORMAT_R8G8B8A8_UNORM, 12},
    };
    VkVertexInputBindingDescription text_binding = {0, sizeof(TextVertex), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription text_attrs[] = {
        {0, 0, VK_FORMAT_R32G32_SFLOAT, 0},
        {1, 0, VK_FORMAT_R32G32_SFLOAT, 8},
        {2, 0, VK_FORMAT_R8G8B8A8_UNORM, 16},
    };

    PipelineDesc mesh = {L"mesh.vert.spv", L"mesh.frag.spv", &mesh_binding, mesh_attrs, 2,
                         VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_CULL_MODE_BACK_BIT, true, true, 0};
    PipelineDesc line = {L"line.vert.spv", L"line.frag.spv", &line_binding, line_attrs, 2,
                         VK_PRIMITIVE_TOPOLOGY_LINE_LIST, VK_CULL_MODE_NONE, true, false, 1};
    PipelineDesc text = {L"text.vert.spv", L"text.frag.spv", &text_binding, text_attrs, 3,
                         VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_CULL_MODE_NONE, false, false, 1, r->swap_format,
                         VK_SAMPLE_COUNT_1_BIT, true};
    PipelineDesc down = {L"post.vert.spv", L"bloom_down.frag.spv", nullptr, nullptr, 0,
                         VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_CULL_MODE_NONE, false, false, 0, VK_FORMAT_UNDEFINED,
                         VK_SAMPLE_COUNT_1_BIT, true};
    PipelineDesc upd = {L"post.vert.spv", L"bloom_up.frag.spv", nullptr, nullptr, 0,
                        VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_CULL_MODE_NONE, false, false, 2, VK_FORMAT_UNDEFINED,
                        VK_SAMPLE_COUNT_1_BIT, true};
    PipelineDesc comp = {L"post.vert.spv", L"composite.frag.spv", nullptr, nullptr, 0,
                         VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_CULL_MODE_NONE, false, false, 0, r->swap_format,
                         VK_SAMPLE_COUNT_1_BIT, true};
    PipelineDesc sky = {L"sky.vert.spv", L"sky.frag.spv", nullptr, nullptr, 0,
                        VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_CULL_MODE_NONE, true, false, 0};
    PipelineDesc atmo = {L"mesh.vert.spv", L"atmo.frag.spv", &mesh_binding, mesh_attrs, 2,
                         VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_CULL_MODE_BACK_BIT, true, false, 2};

    VkPipeline p_mesh = create_pipeline(r, mesh);
    VkPipeline p_line = create_pipeline(r, line);
    VkPipeline p_text = create_pipeline(r, text);
    VkPipeline p_sky = create_pipeline(r, sky);
    VkPipeline p_atmo = create_pipeline(r, atmo);
    VkPipeline p_shadow = create_shadow_pipeline(r, &mesh_binding, mesh_attrs, 2);
    VkPipeline p_down = create_pipeline(r, down);
    VkPipeline p_up = create_pipeline(r, upd);
    VkPipeline p_comp = create_pipeline(r, comp);
    if (!p_down || !p_up || !p_comp) {
        LOGE("post-processing pipelines failed");
        if (p_down) vkDestroyPipeline(r->device, p_down, nullptr);
        if (p_up) vkDestroyPipeline(r->device, p_up, nullptr);
        if (p_comp) vkDestroyPipeline(r->device, p_comp, nullptr);
        p_down = p_up = p_comp = VK_NULL_HANDLE;
    }
    if (!p_shadow) LOGW("shadow pipeline failed; shadows off");
    if (!p_mesh || !p_line || !p_text || !p_sky || !p_atmo) {
        if (p_sky) vkDestroyPipeline(r->device, p_sky, nullptr);
        if (p_atmo) vkDestroyPipeline(r->device, p_atmo, nullptr);
        if (p_mesh) vkDestroyPipeline(r->device, p_mesh, nullptr);
        if (p_line) vkDestroyPipeline(r->device, p_line, nullptr);
        if (p_text) vkDestroyPipeline(r->device, p_text, nullptr);
        return false;
    }
    if (r->mesh_pipeline) vkDestroyPipeline(r->device, r->mesh_pipeline, nullptr);
    if (r->line_pipeline) vkDestroyPipeline(r->device, r->line_pipeline, nullptr);
    if (r->text_pipeline) vkDestroyPipeline(r->device, r->text_pipeline, nullptr);
    r->mesh_pipeline = p_mesh;
    r->line_pipeline = p_line;
    r->text_pipeline = p_text;
    if (r->sky_pipeline) vkDestroyPipeline(r->device, r->sky_pipeline, nullptr);
    if (r->atmo_pipeline) vkDestroyPipeline(r->device, r->atmo_pipeline, nullptr);
    r->sky_pipeline = p_sky;
    r->atmo_pipeline = p_atmo;
    if (r->shadow_pipeline) vkDestroyPipeline(r->device, r->shadow_pipeline, nullptr);
    r->shadow_pipeline = p_shadow;
    if (p_comp) {
        if (r->bloom_down_pipeline) vkDestroyPipeline(r->device, r->bloom_down_pipeline, nullptr);
        if (r->bloom_up_pipeline) vkDestroyPipeline(r->device, r->bloom_up_pipeline, nullptr);
        if (r->composite_pipeline) vkDestroyPipeline(r->device, r->composite_pipeline, nullptr);
        r->bloom_down_pipeline = p_down;
        r->bloom_up_pipeline = p_up;
        r->composite_pipeline = p_comp;
    }
    return true;
}

static bool read_shader_times(Renderer* r, u64 out[SHADER_COUNT]) {
    for (u32 i = 0; i < SHADER_COUNT; ++i) {
        wchar_t path[MAX_PATH];
        wsprintfW(path, L"%s\\%s", r->shader_dir, g_shader_files[i]);
        if (!win32_file_time(path, &out[i])) return false;
    }
    return true;
}

void renderer_check_shader_reload(Renderer* r) {
    wchar_t lock[MAX_PATH];
    wsprintfW(lock, L"%s\\shaders.lock", r->shader_dir);
    if (win32_file_exists(lock)) return;  // build.bat is mid-compile
    u64 times[SHADER_COUNT];
    if (!read_shader_times(r, times)) return;  // mid-build; try again later
    if (memcmp(times, r->shader_times, sizeof(times)) == 0) return;
    vkDeviceWaitIdle(r->device);
    if (build_pipelines(r)) {
        r->shader_reloads += 1;
        LOGI("Shaders reloaded (%u)", r->shader_reloads);
    } else {
        LOGE("Shader reload failed; keeping the previous pipelines");
    }
    memcpy(r->shader_times, times, sizeof(times));
}

// ---------------------------------------------------------------------------------------------
// Descriptors, frames, meshes

static bool create_descriptors(Renderer* r) {
    VkDescriptorSetLayoutBinding bindings[2] = {};
    bindings[0].binding = 0;
    bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    bindings[0].descriptorCount = 1;
    bindings[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    bindings[1].binding = 1;
    bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[1].descriptorCount = MAX_TEXTURES;
    bindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    // Bindless texture table: slots that were never written are allowed.
    VkDescriptorBindingFlags flags[2] = {0, VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT};
    VkDescriptorSetLayoutBindingFlagsCreateInfo flags_info = {
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO};
    flags_info.bindingCount = 2;
    flags_info.pBindingFlags = flags;
    VkDescriptorSetLayoutCreateInfo layout = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    layout.pNext = &flags_info;
    layout.bindingCount = 2;
    layout.pBindings = bindings;
    VK_CHECK(vkCreateDescriptorSetLayout(r->device, &layout, nullptr, &r->set_layout));

    VkPushConstantRange push = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(MeshPush)};
    VkPipelineLayoutCreateInfo pl = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &r->set_layout;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &push;
    VK_CHECK(vkCreatePipelineLayout(r->device, &pl, nullptr, &r->pipeline_layout));

    VkDescriptorPoolSize sizes[] = {
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, MAX_FRAMES_IN_FLIGHT},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, MAX_TEXTURES * MAX_FRAMES_IN_FLIGHT},
    };
    VkDescriptorPoolCreateInfo pool = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = MAX_FRAMES_IN_FLIGHT;
    pool.poolSizeCount = ARRAY_COUNT(sizes);
    pool.pPoolSizes = sizes;
    VK_CHECK(vkCreateDescriptorPool(r->device, &pool, nullptr, &r->descriptor_pool));

    VkSamplerCreateInfo sampler = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.magFilter = VK_FILTER_LINEAR;
    sampler.minFilter = VK_FILTER_LINEAR;
    sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.maxLod = 0.0f;
    VK_CHECK(vkCreateSampler(r->device, &sampler, nullptr, &r->sampler));
    return true;
}

static void create_timestamps(Renderer* r) {
    if (!r->phys_props.limits.timestampComputeAndGraphics) {
        LOGW("GPU timestamps not supported; the perf HUD shows no GPU pass times");
        return;
    }
    VkQueryPoolCreateInfo q = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    q.queryType = VK_QUERY_TYPE_TIMESTAMP;
    q.queryCount = MAX_FRAMES_IN_FLIGHT * 5;
    if (vkCreateQueryPool(r->device, &q, nullptr, &r->ts_pool) != VK_SUCCESS) r->ts_pool = VK_NULL_HANDLE;
    r->ts_period_ns = (f64)r->phys_props.limits.timestampPeriod;
}

static bool create_frames(Renderer* r) {
    for (u32 i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
        FrameResources* f = &r->frames[i];
        VkCommandPoolCreateInfo pool = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pool.queueFamilyIndex = r->queue_family;
        VK_CHECK(vkCreateCommandPool(r->device, &pool, nullptr, &f->pool));
        VkCommandBufferAllocateInfo alloc = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        alloc.commandPool = f->pool;
        alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        alloc.commandBufferCount = 1;
        VK_CHECK(vkAllocateCommandBuffers(r->device, &alloc, &f->cmd));
        VkFenceCreateInfo fence = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        VK_CHECK(vkCreateFence(r->device, &fence, nullptr, &f->fence));
        VkSemaphoreCreateInfo sem = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VK_CHECK(vkCreateSemaphore(r->device, &sem, nullptr, &f->image_acquired));

        VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        if (!gpu_create_buffer(&r->mem, sizeof(FrameUniforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, host,
                               &f->frame_ubo) ||
            !gpu_create_buffer(&r->mem, (u64)r->line_capacity * sizeof(LineVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                               host, &f->line_vertices) ||
            !gpu_create_buffer(&r->mem, (u64)r->text_capacity * sizeof(TextVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                               host, &f->text_vertices))
            return false;

        VkDescriptorSetAllocateInfo set = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        set.descriptorPool = r->descriptor_pool;
        set.descriptorSetCount = 1;
        set.pSetLayouts = &r->set_layout;
        VK_CHECK(vkAllocateDescriptorSets(r->device, &set, &f->set));
        VkDescriptorBufferInfo ubo = {f->frame_ubo.buffer, 0, sizeof(FrameUniforms)};
        VkWriteDescriptorSet write = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = f->set;
        write.dstBinding = 0;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        write.pBufferInfo = &ubo;
        vkUpdateDescriptorSets(r->device, 1, &write, 0, nullptr);
    }
    return true;
}

static bool create_cube(Renderer* r) {
    // Unit cube centred on the origin, 4 vertices per face so each face has a flat normal.
    MeshVertex v[24];
    u16 idx[36];
    const vec3 normals[6] = {V3(1, 0, 0), V3(-1, 0, 0), V3(0, 1, 0), V3(0, -1, 0), V3(0, 0, 1), V3(0, 0, -1)};
    for (u32 f = 0; f < 6; ++f) {
        vec3 n = normals[f], t, b;
        basis_from_normal(n, &t, &b);
        const f32 su[4] = {-1, 1, 1, -1}, sv[4] = {-1, -1, 1, 1};
        for (u32 k = 0; k < 4; ++k) {
            vec3 p = (n + t * su[k] + b * sv[k]) * 0.5f;
            v[f * 4 + k] = {p.x, p.y, p.z, n.x, n.y, n.z};
        }
        // (t, b, n) is right-handed, so this order is counter-clockwise seen from outside.
        const u16 order[6] = {0, 1, 2, 0, 2, 3};
        for (u32 k = 0; k < 6; ++k) idx[f * 6 + k] = (u16)(f * 4 + order[k]);
    }
    MeshGpu* m = &r->meshes[MESH_CUBE];
    if (!gpu_create_buffer(&r->mem, sizeof(v), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                           VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &m->vertices) ||
        !gpu_create_buffer(&r->mem, sizeof(idx), VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                           VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &m->indices))
        return false;
    m->index_count = 36;
    return upload_to_buffer(&r->uploader, m->vertices.buffer, 0, v, sizeof(v)) &&
           upload_to_buffer(&r->uploader, m->indices.buffer, 0, idx, sizeof(idx));
}

static MeshVertex g_sphere_vertices[ICOSPHERE_VERTS];
static u16 g_sphere_indices[ICOSPHERE_VERTS];
static vec3 g_sphere_positions[ICOSPHERE_VERTS];

static bool create_sphere(Renderer* r) {
    // The same icosphere game.dll collides with, so planets look exactly like they collide.
    u32 n = icosphere_build(ICOSPHERE_SUBDIV, g_sphere_positions);
    for (u32 i = 0; i < n; ++i) {
        vec3 p = g_sphere_positions[i];
        g_sphere_vertices[i] = {p.x, p.y, p.z, p.x, p.y, p.z};
        g_sphere_indices[i] = (u16)i;
    }
    MeshGpu* m = &r->meshes[MESH_SPHERE];
    u64 vsize = (u64)n * sizeof(MeshVertex), isize = (u64)n * sizeof(u16);
    if (!gpu_create_buffer(&r->mem, vsize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                           VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &m->vertices) ||
        !gpu_create_buffer(&r->mem, isize, VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                           VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &m->indices))
        return false;
    m->index_count = n;
    return upload_to_buffer(&r->uploader, m->vertices.buffer, 0, g_sphere_vertices, vsize) &&
           upload_to_buffer(&r->uploader, m->indices.buffer, 0, g_sphere_indices, isize);
}

static MeshVertex g_torus_vertices[TORUS_VERTS];
static u16 g_torus_indices[TORUS_VERTS];
static vec3 g_torus_pos[TORUS_VERTS], g_torus_nrm[TORUS_VERTS];

static bool create_torus(Renderer* r) {
    u32 n = torus_build(g_torus_pos, g_torus_nrm);
    for (u32 i = 0; i < n; ++i) {
        vec3 p = g_torus_pos[i], q = g_torus_nrm[i];
        g_torus_vertices[i] = {p.x, p.y, p.z, q.x, q.y, q.z};
        g_torus_indices[i] = (u16)i;
    }
    MeshGpu* m = &r->meshes[MESH_TORUS];
    u64 vsize = (u64)n * sizeof(MeshVertex), isize = (u64)n * sizeof(u16);
    if (!gpu_create_buffer(&r->mem, vsize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                           VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &m->vertices) ||
        !gpu_create_buffer(&r->mem, isize, VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                           VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &m->indices))
        return false;
    m->index_count = n;
    return upload_to_buffer(&r->uploader, m->vertices.buffer, 0, g_torus_vertices, vsize) &&
           upload_to_buffer(&r->uploader, m->indices.buffer, 0, g_torus_indices, isize);
}

u32 renderer_create_mesh(Renderer* r, const char* key, const f32* vertices, u32 vertex_count, const u32* indices,
                         u32 index_count) {
    if (!vertex_count || !index_count) return MESH_INVALID;
    u32 slot = MESH_DYNAMIC_MAX;
    for (u32 i = 0; i < MESH_DYNAMIC_MAX && slot == MESH_DYNAMIC_MAX; ++i)
        if (r->dyn_meshes[i].key[0] && strcmp(r->dyn_meshes[i].key, key) == 0) slot = i;
    for (u32 i = 0; i < MESH_DYNAMIC_MAX && slot == MESH_DYNAMIC_MAX; ++i)
        if (!r->dyn_meshes[i].key[0]) slot = i;
    if (slot == MESH_DYNAMIC_MAX) {
        LOGE("create_mesh: no free mesh slot for %s", key);
        return MESH_INVALID;
    }
    MeshGpu* m = &r->dyn_meshes[slot];
    if (m->vertices.buffer) {  // replacing (a hot reload): make sure no frame still uses the old one
        vkDeviceWaitIdle(r->device);
        gpu_destroy_buffer(&r->mem, &m->vertices);
        gpu_destroy_buffer(&r->mem, &m->indices);
    }
    memset(m, 0, sizeof(*m));
    u64 vsize = (u64)vertex_count * 6 * sizeof(f32), isize = (u64)index_count * sizeof(u32);
    if (!gpu_create_buffer(&r->mem, vsize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                           VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &m->vertices) ||
        !gpu_create_buffer(&r->mem, isize, VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                           VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &m->indices) ||
        !upload_to_buffer(&r->uploader, m->vertices.buffer, 0, vertices, vsize) ||
        !upload_to_buffer(&r->uploader, m->indices.buffer, 0, indices, isize)) {
        LOGE("create_mesh: could not create or upload %s (%u vertices, %u indices)", key, vertex_count, index_count);
        gpu_destroy_buffer(&r->mem, &m->vertices);
        gpu_destroy_buffer(&r->mem, &m->indices);
        memset(m, 0, sizeof(*m));
        return MESH_INVALID;
    }
    m->index_count = index_count;
    m->index_type = VK_INDEX_TYPE_UINT32;
    vec3 lo = V3(1e30f, 1e30f, 1e30f), hi = V3(-1e30f, -1e30f, -1e30f);
    for (u32 i = 0; i < vertex_count; ++i) {
        vec3 p = V3(vertices[i * 6], vertices[i * 6 + 1], vertices[i * 6 + 2]);
        lo = V3(minf(lo.x, p.x), minf(lo.y, p.y), minf(lo.z, p.z));
        hi = V3(maxf(hi.x, p.x), maxf(hi.y, p.y), maxf(hi.z, p.z));
    }
    m->bound_center = (lo + hi) * 0.5f;
    m->bound_radius = length(hi - lo) * 0.5f;
    snprintf(m->key, sizeof(m->key), "%s", key);
    LOGI("mesh %s: %u vertices, %u triangles (id %u)", key, vertex_count, index_count / 3, MESH_DYNAMIC_BASE + slot);
    return MESH_DYNAMIC_BASE + slot;
}

// The GPU mesh for a DrawMesh, or null.
static const MeshGpu* resolve_mesh(const Renderer* r, u32 id) {
    if (id < MESH_COUNT && id != MESH_ATMOSPHERE) return r->meshes[id].vertices.buffer ? &r->meshes[id] : nullptr;
    if (id >= MESH_DYNAMIC_BASE && id < MESH_DYNAMIC_BASE + MESH_DYNAMIC_MAX) {
        const MeshGpu* m = &r->dyn_meshes[id - MESH_DYNAMIC_BASE];
        return m->vertices.buffer ? m : nullptr;
    }
    return nullptr;
}

static void draw_mesh(VkCommandBuffer cmd, const Renderer* r, const MeshGpu* m, const DrawMesh* d) {
    VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &m->vertices.buffer, &zero);
    vkCmdBindIndexBuffer(cmd, m->indices.buffer, 0, m->index_type);
    MeshPush push = {d->model, d->color};
    vkCmdPushConstants(cmd, r->pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof(push), &push);
    u32 first = d->index_count ? d->first_index : 0;
    u32 count = d->index_count ? d->index_count : m->index_count;
    if (first + count > m->index_count) return;
    vkCmdDrawIndexed(cmd, count, 1, first, 0, 0);
}

bool renderer_upload_font(Renderer* r, const FontAtlas* font) {
    if (!gpu_create_image(&r->mem, font->width, font->height, VK_FORMAT_R8_UNORM,
                          VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_SAMPLE_COUNT_1_BIT,
                          VK_IMAGE_ASPECT_COLOR_BIT, &r->font_image))
        return false;
    if (!upload_to_image(&r->uploader, r->font_image.image, font->width, font->height, font->pixels,
                         (u64)font->width * font->height))
        return false;
    // Texture slot 0 in the bindless table.
    for (u32 i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
        VkDescriptorImageInfo image = {r->sampler, r->font_image.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = r->frames[i].set;
        write.dstBinding = 1;
        write.dstArrayElement = 0;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &image;
        vkUpdateDescriptorSets(r->device, 1, &write, 0, nullptr);
    }
    return true;
}

// ---------------------------------------------------------------------------------------------

bool renderer_init(Renderer* r, Arena* permanent, HINSTANCE instance, HWND hwnd, bool enable_validation,
                   const wchar_t* shader_dir, u32 max_line_vertices, u32 max_text_vertices) {
    memset(r, 0, sizeof(*r));
    r->wanted_present_mode = VK_PRESENT_MODE_IMMEDIATE_KHR;
    r->frames_in_flight = 2;  // two slots; the frame pacer decides how far the CPU may run ahead
    r->line_capacity = max_line_vertices;
    r->text_capacity = max_text_vertices;
    lstrcpynW(r->shader_dir, shader_dir, MAX_PATH);
    u64 scratch_size = MEGABYTES(4);
    arena_init(&r->scratch, arena_push(permanent, scratch_size), scratch_size);

    if (!create_instance(r, enable_validation)) return false;
    VkWin32SurfaceCreateInfoKHR surface = {VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
    surface.hinstance = instance;
    surface.hwnd = hwnd;
    VK_CHECK(vkCreateWin32SurfaceKHR(r->instance, &surface, nullptr, &r->surface));
    if (!pick_device(r) || !create_device(r)) return false;

    gpu_memory_init(&r->mem, permanent, r->phys, r->device, MEGABYTES(64));
    if (!uploader_init(&r->uploader, &r->mem, MEGABYTES(32))) return false;

    VkSampleCountFlags counts = r->phys_props.limits.framebufferColorSampleCounts &
                                r->phys_props.limits.framebufferDepthSampleCounts;
    r->samples = (counts & VK_SAMPLE_COUNT_4_BIT)   ? VK_SAMPLE_COUNT_4_BIT
                 : (counts & VK_SAMPLE_COUNT_2_BIT) ? VK_SAMPLE_COUNT_2_BIT
                                                    : VK_SAMPLE_COUNT_1_BIT;
    r->depth_format = VK_FORMAT_D32_SFLOAT;
    r->hdr_format = VK_FORMAT_R16G16B16A16_SFLOAT;

    if (!choose_surface_format(r)) return false;
    // A minimised start has no swapchain yet; the first visible frame creates it.
    RECT rc;
    GetClientRect(hwnd, &rc);
    create_swapchain(r, (u32)(rc.right - rc.left), (u32)(rc.bottom - rc.top));
    if (!create_descriptors(r) || !create_frames(r) || !create_cube(r) || !create_sphere(r) || !create_torus(r) ||
        !create_shadow_map(r))
        return false;
    write_post_descriptors(r);  // the swapchain (and HDR target) may predate the descriptor sets
    create_timestamps(r);
    if (!build_pipelines(r)) return false;
    read_shader_times(r, r->shader_times);
    return true;
}

void renderer_shutdown(Renderer* r) {
    if (!r->device) {
        if (r->surface) vkDestroySurfaceKHR(r->instance, r->surface, nullptr);
        if (r->instance) vkDestroyInstance(r->instance, nullptr);
        return;
    }
    vkDeviceWaitIdle(r->device);
    for (u32 i = 0; i < MESH_DYNAMIC_MAX; ++i) {
        gpu_destroy_buffer(&r->mem, &r->dyn_meshes[i].vertices);
        gpu_destroy_buffer(&r->mem, &r->dyn_meshes[i].indices);
    }
    for (u32 i = 0; i < MESH_COUNT; ++i) {
        gpu_destroy_buffer(&r->mem, &r->meshes[i].vertices);
        gpu_destroy_buffer(&r->mem, &r->meshes[i].indices);
    }
    gpu_destroy_image(&r->mem, &r->font_image);
    for (u32 i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
        FrameResources* f = &r->frames[i];
        gpu_destroy_buffer(&r->mem, &f->frame_ubo);
        gpu_destroy_buffer(&r->mem, &f->line_vertices);
        gpu_destroy_buffer(&r->mem, &f->text_vertices);
        if (f->image_acquired) vkDestroySemaphore(r->device, f->image_acquired, nullptr);
        if (f->fence) vkDestroyFence(r->device, f->fence, nullptr);
        if (f->pool) vkDestroyCommandPool(r->device, f->pool, nullptr);
    }
    if (r->mesh_pipeline) vkDestroyPipeline(r->device, r->mesh_pipeline, nullptr);
    if (r->line_pipeline) vkDestroyPipeline(r->device, r->line_pipeline, nullptr);
    if (r->text_pipeline) vkDestroyPipeline(r->device, r->text_pipeline, nullptr);
    if (r->sky_pipeline) vkDestroyPipeline(r->device, r->sky_pipeline, nullptr);
    if (r->atmo_pipeline) vkDestroyPipeline(r->device, r->atmo_pipeline, nullptr);
    if (r->sampler) vkDestroySampler(r->device, r->sampler, nullptr);
    if (r->shadow_sampler) vkDestroySampler(r->device, r->shadow_sampler, nullptr);
    if (r->ts_pool) vkDestroyQueryPool(r->device, r->ts_pool, nullptr);
    if (r->shadow_pipeline) vkDestroyPipeline(r->device, r->shadow_pipeline, nullptr);
    if (r->bloom_down_pipeline) vkDestroyPipeline(r->device, r->bloom_down_pipeline, nullptr);
    if (r->bloom_up_pipeline) vkDestroyPipeline(r->device, r->bloom_up_pipeline, nullptr);
    if (r->composite_pipeline) vkDestroyPipeline(r->device, r->composite_pipeline, nullptr);
    gpu_destroy_image(&r->mem, &r->shadow_map);
    if (r->descriptor_pool) vkDestroyDescriptorPool(r->device, r->descriptor_pool, nullptr);
    if (r->pipeline_layout) vkDestroyPipelineLayout(r->device, r->pipeline_layout, nullptr);
    if (r->set_layout) vkDestroyDescriptorSetLayout(r->device, r->set_layout, nullptr);
    destroy_swapchain_resources(r);
    if (r->swapchain) vkDestroySwapchainKHR(r->device, r->swapchain, nullptr);
    gpu_destroy_buffer(&r->mem, &r->capture_buffer);
    uploader_shutdown(&r->uploader, &r->mem);
    gpu_memory_shutdown(&r->mem);
    vkDestroyDevice(r->device, nullptr);
    vkDestroySurfaceKHR(r->instance, r->surface, nullptr);
    if (r->messenger) {
        auto destroy_messenger = (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(
            r->instance, "vkDestroyDebugUtilsMessengerEXT");
        if (destroy_messenger) destroy_messenger(r->instance, r->messenger, nullptr);
    }
    vkDestroyInstance(r->instance, nullptr);
    LOGI("Renderer shut down (validation: %ld errors, %ld warnings)", r->validation_errors, r->validation_warnings);
}

void renderer_set_frames_in_flight(Renderer* r, u32 count) {
    if (count < 1) count = 1;
    if (count > MAX_FRAMES_IN_FLIGHT) count = MAX_FRAMES_IN_FLIGHT;
    if (count == r->frames_in_flight) return;
    if (r->frame_open || r->present_pending) return;
    // Drain the GPU so every frame slot's fence and staging space is free before re-slotting.
    vkDeviceWaitIdle(r->device);
    for (u32 i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) ring_retire_frame(&r->uploader.ring, i);
    r->frames_in_flight = count;
    r->frame_slot = 0;
    LOGI("Frames in flight: %u", count);
}

void renderer_mark_resized(Renderer* r) { r->swapchain_dirty = true; }

// ---------------------------------------------------------------------------------------------
// Frame

static void image_barrier(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect, VkImageLayout old_layout,
                          VkImageLayout new_layout, VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
                          VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access) {
    VkImageMemoryBarrier2 b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = src_stage;
    b.srcAccessMask = src_access;
    b.dstStageMask = dst_stage;
    b.dstAccessMask = dst_access;
    b.oldLayout = old_layout;
    b.newLayout = new_layout;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {aspect, 0, 1, 0, 1};
    VkDependencyInfo dep = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &dep);
}

bool renderer_begin_frame(Renderer* r, u32 width, u32 height) {
    r->frame_open = false;
    if (width == 0 || height == 0) return false;  // minimised
    if (r->swapchain_dirty || r->extent.width != width || r->extent.height != height) {
        if (!create_swapchain(r, width, height)) return false;
    }

    // Wait for this slot's previous frame before the caller reads input: any wait here happens
    // before the aim is sampled, so it costs no latency (Quark "LOW LATENCY").
    FrameResources* f = &r->frames[r->frame_slot];
    vkWaitForFences(r->device, 1, &f->fence, VK_TRUE, UINT64_MAX);
    ring_retire_frame(&r->uploader.ring, r->frame_slot);

    VkResult acquire = vkAcquireNextImageKHR(r->device, r->swapchain, UINT64_MAX, f->image_acquired, VK_NULL_HANDLE,
                                             &r->image_index);
    if (acquire == VK_ERROR_OUT_OF_DATE_KHR) {
        r->swapchain_dirty = true;
        return false;
    }
    if (acquire != VK_SUCCESS && acquire != VK_SUBOPTIMAL_KHR) {
        LOGE("vkAcquireNextImageKHR failed (%d)", (int)acquire);
        return false;
    }
    r->acquire_suboptimal = acquire == VK_SUBOPTIMAL_KHR;
    r->frame_open = true;
    return true;
}

// Live-edit screenshots ------------------------------------------------------------------------

// Decides whether this frame copies the swapchain image back, sizing the host buffer first.
static bool capture_begin(Renderer* r) {
    if (!r->capture_requested || r->capture_pending) return false;
    r->capture_requested = false;
    bool bgr = r->swap_format == VK_FORMAT_B8G8R8A8_UNORM || r->swap_format == VK_FORMAT_B8G8R8A8_SRGB;
    bool rgb = r->swap_format == VK_FORMAT_R8G8B8A8_UNORM || r->swap_format == VK_FORMAT_R8G8B8A8_SRGB;
    if (!r->swap_can_copy || (!bgr && !rgb)) {
        if (!r->capture_warned) LOGW("screenshots: swapchain format %d cannot be copied back; capture disabled", (int)r->swap_format);
        r->capture_warned = true;
        return false;
    }
    u64 bytes = (u64)r->extent.width * r->extent.height * 4;
    if (r->capture_buffer.size < bytes) {
        gpu_destroy_buffer(&r->mem, &r->capture_buffer);  // not in use: no capture is pending
        if (!gpu_create_buffer(&r->mem, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                               VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                               &r->capture_buffer) ||
            !r->capture_buffer.alloc.mapped) {
            if (!r->capture_warned) LOGW("screenshots: could not allocate a %.1f MB readback buffer", bytes / 1048576.0);
            r->capture_warned = true;
            gpu_destroy_buffer(&r->mem, &r->capture_buffer);
            return false;
        }
    }
    r->capture_pending = true;
    r->capture_slot = r->frame_slot;
    r->capture_width = r->extent.width;
    r->capture_height = r->extent.height;
    r->capture_bgr = bgr;
    return true;
}

void renderer_request_capture(Renderer* r) { r->capture_requested = true; }

const u8* renderer_take_capture(Renderer* r, u32* width, u32* height, bool* bgr) {
    if (!r->capture_pending || !renderer_slot_done(r, r->capture_slot)) return nullptr;
    r->capture_pending = false;
    *width = r->capture_width;
    *height = r->capture_height;
    *bgr = r->capture_bgr;
    return r->capture_buffer.alloc.mapped;
}

// Frustum culling (main pass only: off-screen objects still cast shadows). Planes from the
// view-projection rows: left, right, bottom, top and near (reverse-Z: depth <= 1).
struct Frustum {
    vec4 planes[5];
};

static Frustum frustum_from(const mat4& vp) {
    auto row = [&](int i) { return V4(vp.m[0 * 4 + i], vp.m[1 * 4 + i], vp.m[2 * 4 + i], vp.m[3 * 4 + i]); };
    vec4 r0 = row(0), r1 = row(1), r2 = row(2), r3 = row(3);
    Frustum f;
    f.planes[0] = r3 + r0;
    f.planes[1] = r3 - r0;
    f.planes[2] = r3 + r1;
    f.planes[3] = r3 - r1;
    f.planes[4] = r3 - r2;
    for (u32 i = 0; i < 5; ++i) {
        f32 len = length(V3(f.planes[i].x, f.planes[i].y, f.planes[i].z));
        if (len > 1e-9f) f.planes[i] = f.planes[i] * (1.0f / len);
    }
    return f;
}

static bool mesh_visible(const Frustum& f, const MeshGpu* m, u32 id, const mat4& model) {
    vec3 c = m->bound_center;
    f32 r = m->bound_radius;
    if (r <= 0.0f) r = id == MESH_CUBE ? 0.87f : id == MESH_TORUS ? 1.31f : 1.0f;
    vec3 wc = mat4_transform_point(model, c);
    f32 sx = length(V3(model.m[0], model.m[1], model.m[2])), sy = length(V3(model.m[4], model.m[5], model.m[6])),
        sz = length(V3(model.m[8], model.m[9], model.m[10]));
    f32 wr = r * maxf(sx, maxf(sy, sz));
    for (u32 i = 0; i < 5; ++i)
        if (dot(V3(f.planes[i].x, f.planes[i].y, f.planes[i].z), wc) + f.planes[i].w < -wr) return false;
    return true;
}

void renderer_set_msaa(Renderer* r, u32 samples) {
    VkSampleCountFlags counts = r->phys_props.limits.framebufferColorSampleCounts & r->phys_props.limits.framebufferDepthSampleCounts;
    VkSampleCountFlagBits want = samples >= 4 && (counts & VK_SAMPLE_COUNT_4_BIT)   ? VK_SAMPLE_COUNT_4_BIT
                                 : samples >= 2 && (counts & VK_SAMPLE_COUNT_2_BIT) ? VK_SAMPLE_COUNT_2_BIT
                                                                                    : VK_SAMPLE_COUNT_1_BIT;
    if (want == r->samples) return;
    vkDeviceWaitIdle(r->device);
    r->samples = want;
    build_pipelines(r);
    r->swapchain_dirty = true;  // the MSAA colour and depth targets are recreated next frame
    LOGI("MSAA: %ux", (u32)want);
}

void renderer_draw_frame(Renderer* r, const RenderFrame* frame, const DebugDraw* dd) {
    if (!r->frame_open) return;
    r->frame_open = false;
    FrameResources* f = &r->frames[r->frame_slot];
    u32 image_index = r->image_index;
    vkResetFences(r->device, 1, &f->fence);
    vkResetCommandPool(r->device, f->pool, 0);

    VkCommandBuffer cmd = f->cmd;
    VkCommandBufferBeginInfo begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &begin);
    uploader_record(&r->uploader, cmd);
    // GPU timings: read this slot's previous results (its fence has signalled), then restart.
    const u32 TS = 5;
    u32 ts_base = r->frame_slot * TS;
    if (r->ts_pool) {
        if (r->ts_written[r->frame_slot]) {
            u64 ts[TS];
            if (vkGetQueryPoolResults(r->device, r->ts_pool, ts_base, TS, sizeof(ts), ts, sizeof(u64), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
                for (u32 k = 0; k < 4; ++k) {
                    u64 a = k == 3 ? ts[0] : ts[k], b = k == 3 ? ts[4] : ts[k + 1];
                    f64 ms = b > a ? (f64)(b - a) * r->ts_period_ns * 1e-6 : 0.0;
                    r->gpu_ms[k] += (ms - r->gpu_ms[k]) * 0.05;
                }
            }
        }
        vkCmdResetQueryPool(cmd, r->ts_pool, ts_base, TS);
        vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_NONE, r->ts_pool, ts_base + 0);
        r->ts_written[r->frame_slot] = true;
    }

    // Per-frame data into host-visible buffers this frame slot owns.
    f32 aspect = (f32)r->extent.width / (f32)r->extent.height;
    f32 fov_y = fov_horizontal_to_vertical(deg_to_rad(frame->fov_x_deg), aspect);
    mat4 proj = mat4_perspective_reverse_z(fov_y, aspect, frame->near_z);
    FrameUniforms u;
    u.view_proj = proj * mat4_view(frame->camera_pos, frame->camera_rot);
    mat4_inverse(u.view_proj, &u.inv_view_proj);
    u.light_view_proj = shadow_matrix(frame->camera_pos, normalize_or(frame->sun_dir, V3(0, 1, 0)));
    bool shadows = r->shadow_pipeline && !r->shadows_off;
    u.shadow = V4(1.0f / SHADOW_SIZE, 0.0015f, shadows ? 1.0f : 0.0f, 0.06f);
    u.sky_up = V4(quat_rotate(frame->camera_basis, V3(0, 1, 0)), 0);
    u.camera_pos = V4(frame->camera_pos, 1);
    u.sun_dir = V4(normalize_or(frame->sun_dir, V3(0, 1, 0)), 0);
    u.sun_color = V4(frame->sun_color, 0);
    u.ambient = V4(frame->ambient_color, 0);
    memcpy(f->frame_ubo.alloc.mapped, &u, sizeof(u));
    u32 line_count = dd->line_count < r->line_capacity ? dd->line_count : r->line_capacity;
    u32 text_count = dd->text_count < r->text_capacity ? dd->text_count : r->text_capacity;
    if (line_count) memcpy(f->line_vertices.alloc.mapped, dd->lines, line_count * sizeof(LineVertex));
    if (text_count) memcpy(f->text_vertices.alloc.mapped, dd->text, text_count * sizeof(TextVertex));

    // Sun shadow map: depth-only pass from the sun, then readable by the mesh shader.
    if (shadows) {
        image_barrier(cmd, r->shadow_map.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                      VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                      VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                      VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
        VkRenderingAttachmentInfo sd = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        sd.imageView = r->shadow_map.view;
        sd.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        sd.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        sd.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        sd.clearValue.depthStencil = {1.0f, 0};
        VkRenderingInfo srend = {VK_STRUCTURE_TYPE_RENDERING_INFO};
        srend.renderArea = {{0, 0}, {SHADOW_SIZE, SHADOW_SIZE}};
        srend.layerCount = 1;
        srend.pDepthAttachment = &sd;
        vkCmdBeginRendering(cmd, &srend);
        VkViewport sv = {0, 0, (f32)SHADOW_SIZE, (f32)SHADOW_SIZE, 0, 1};
        VkRect2D ss = {{0, 0}, {SHADOW_SIZE, SHADOW_SIZE}};
        vkCmdSetViewport(cmd, 0, 1, &sv);
        vkCmdSetScissor(cmd, 0, 1, &ss);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->pipeline_layout, 0, 1, &f->set, 0, nullptr);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->shadow_pipeline);
        for (u32 i = 0; i < frame->mesh_count && i < RENDER_MAX_MESHES; ++i) {
            const DrawMesh* d = &frame->meshes[i];
            const MeshGpu* m = resolve_mesh(r, d->mesh);
            if (m) draw_mesh(cmd, r, m, d);
        }
        vkCmdEndRendering(cmd);
        image_barrier(cmd, r->shadow_map.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                      VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }
    if (r->ts_pool) vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT, r->ts_pool, ts_base + 1);
    VkImage swap_image = r->images[image_index];
    bool msaa = r->samples != VK_SAMPLE_COUNT_1_BIT;
    image_barrier(cmd, r->hdr.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                  VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    if (msaa) {
        image_barrier(cmd, r->color_msaa.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT);
    }
    VkPipelineStageFlags2 depth_stages =
        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    image_barrier(cmd, r->depth.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                  VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, depth_stages, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                  depth_stages,
                  VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);

    VkRenderingAttachmentInfo color = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    color.imageView = msaa ? r->color_msaa.view : r->hdr.view;
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = msaa ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
    color.clearValue.color = {{frame->clear_color.x, frame->clear_color.y, frame->clear_color.z, 1.0f}};
    if (msaa) {
        color.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
        color.resolveImageView = r->hdr.view;
        color.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }
    VkRenderingAttachmentInfo depth = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageView = r->depth.view;
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth.clearValue.depthStencil = {0.0f, 0};  // reverse-Z: far is 0

    VkRenderingInfo rendering = {VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea = {{0, 0}, r->extent};
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &color;
    rendering.pDepthAttachment = &depth;
    vkCmdBeginRendering(cmd, &rendering);

    VkViewport viewport = {0, 0, (f32)r->extent.width, (f32)r->extent.height, 0, 1};
    VkRect2D scissor = {{0, 0}, r->extent};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->pipeline_layout, 0, 1, &f->set, 0, nullptr);

    // Meshes
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->mesh_pipeline);
    Frustum frustum = frustum_from(u.view_proj);
    r->drawn_last = r->culled_last = 0;
    for (u32 i = 0; i < frame->mesh_count && i < RENDER_MAX_MESHES; ++i) {
        const DrawMesh* d = &frame->meshes[i];
        const MeshGpu* m = resolve_mesh(r, d->mesh);
        if (!m) continue;
        if (!mesh_visible(frustum, m, d->mesh, d->model)) {
            r->culled_last += 1;
            continue;
        }
        r->drawn_last += 1;
        draw_mesh(cmd, r, m, d);
    }

    // Sky behind everything, then atmosphere shells added over planets and sky.
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->sky_pipeline);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->atmo_pipeline);
    for (u32 i = 0; i < frame->mesh_count && i < RENDER_MAX_MESHES; ++i) {
        const DrawMesh* d = &frame->meshes[i];
        if (d->mesh != MESH_ATMOSPHERE) continue;
        const MeshGpu* m = &r->meshes[MESH_SPHERE];
        VkDeviceSize zero = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &m->vertices.buffer, &zero);
        vkCmdBindIndexBuffer(cmd, m->indices.buffer, 0, VK_INDEX_TYPE_UINT16);
        MeshPush push = {d->model, d->color};
        vkCmdPushConstants(cmd, r->pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(push), &push);
        vkCmdDrawIndexed(cmd, m->index_count, 1, 0, 0, 0);
    }
    // Debug lines
    if (line_count) {
        VkDeviceSize zero = 0;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->line_pipeline);
        vkCmdBindVertexBuffers(cmd, 0, 1, &f->line_vertices.buffer, &zero);
        vkCmdDraw(cmd, line_count, 1, 0, 0);
    }

    vkCmdEndRendering(cmd);
    if (r->ts_pool) vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT, r->ts_pool, ts_base + 2);

    // Post: bloom chain (threshold + downsample, then tent upsample back up), then the tonemapped
    // composite into the swapchain, with the HUD text on top.
    image_barrier(cmd, r->hdr.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                  VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    bool bloom = r->composite_pipeline && r->bloom_count > 0 && frame->bloom_strength > 0.0f && !r->bloom_off;
    auto post_pass = [&](GpuImage* target, VkAttachmentLoadOp load, VkPipeline pipeline, const PostPush& push) {
        VkRenderingAttachmentInfo att = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        att.imageView = target->view;
        att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        att.loadOp = load;
        att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
        ri.renderArea = {{0, 0}, {target->width, target->height}};
        ri.layerCount = 1;
        ri.colorAttachmentCount = 1;
        ri.pColorAttachments = &att;
        vkCmdBeginRendering(cmd, &ri);
        VkViewport vp = {0, 0, (f32)target->width, (f32)target->height, 0, 1};
        VkRect2D sc = {{0, 0}, {target->width, target->height}};
        vkCmdSetViewport(cmd, 0, 1, &vp);
        vkCmdSetScissor(cmd, 0, 1, &sc);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vkCmdPushConstants(cmd, r->pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(push), &push);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRendering(cmd);
    };
    if (bloom) {
        for (u32 i = 0; i < r->bloom_count; ++i) {
            GpuImage* dst = &r->bloom[i];
            const GpuImage* src = i == 0 ? &r->hdr : &r->bloom[i - 1];
            image_barrier(cmd, dst->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                          VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
            PostPush push = {i == 0 ? (u32)HDR_TEXTURE_SLOT : (u32)(BLOOM_TEXTURE_SLOT + i - 1), 0, 1.0f / (f32)src->width,
                             1.0f / (f32)src->height, {i == 0 ? maxf(frame->bloom_threshold, 0.01f) : 0.0f, 0, 0, 0}};
            post_pass(dst, VK_ATTACHMENT_LOAD_OP_DONT_CARE, r->bloom_down_pipeline, push);
            image_barrier(cmd, dst->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                          VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        }
        for (i32 i = (i32)r->bloom_count - 2; i >= 0; --i) {
            GpuImage* dst = &r->bloom[i];
            const GpuImage* src = &r->bloom[i + 1];
            image_barrier(cmd, dst->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                          VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
            PostPush push = {(u32)(BLOOM_TEXTURE_SLOT + i + 1), 0, 1.0f / (f32)src->width, 1.0f / (f32)src->height, {0, 0, 0, 0}};
            post_pass(dst, VK_ATTACHMENT_LOAD_OP_LOAD, r->bloom_up_pipeline, push);
            image_barrier(cmd, dst->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                          VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        }
    }

    if (r->ts_pool) vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT, r->ts_pool, ts_base + 3);
    image_barrier(cmd, swap_image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    {
        VkRenderingAttachmentInfo att = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        att.imageView = r->image_views[image_index];
        att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        att.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
        ri.renderArea = {{0, 0}, r->extent};
        ri.layerCount = 1;
        ri.colorAttachmentCount = 1;
        ri.pColorAttachments = &att;
        vkCmdBeginRendering(cmd, &ri);
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &scissor);
        if (r->composite_pipeline) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->composite_pipeline);
            PostPush push = {HDR_TEXTURE_SLOT, BLOOM_TEXTURE_SLOT, 0, 0,
                             {bloom ? frame->bloom_strength : 0.0f, frame->exposure > 0.0f ? frame->exposure : 1.0f, 0, 0}};
            vkCmdPushConstants(cmd, r->pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                               sizeof(push), &push);
            vkCmdDraw(cmd, 3, 1, 0, 0);
        }

        // HUD text, straight onto the swapchain after the tonemap.
        if (text_count && r->font_image.image) {
            VkDeviceSize zero = 0;
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->text_pipeline);
            vkCmdBindVertexBuffers(cmd, 0, 1, &f->text_vertices.buffer, &zero);
            TextPush push = {(f32)r->extent.width, (f32)r->extent.height, 0, 0};
            vkCmdPushConstants(cmd, r->pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                               sizeof(push), &push);
            vkCmdDraw(cmd, text_count, 1, 0, 0);
        }
        vkCmdEndRendering(cmd);
    }
    if (r->ts_pool) vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, r->ts_pool, ts_base + 4);
    if (capture_begin(r)) {
        // Live-edit screenshot: copy the finished swapchain image (tonemapped, with the HUD) to
        // the host buffer, then hand the image to present as usual.
        image_barrier(cmd, swap_image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        VkBufferImageCopy region = {};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {r->extent.width, r->extent.height, 1};
        vkCmdCopyImageToBuffer(cmd, swap_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, r->capture_buffer.buffer, 1, &region);
        VkMemoryBarrier2 host = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        host.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        host.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        host.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
        host.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
        VkDependencyInfo dep = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers = &host;
        vkCmdPipelineBarrier2(cmd, &dep);
        image_barrier(cmd, swap_image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                      VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_2_COPY_BIT, 0, VK_PIPELINE_STAGE_2_NONE, 0);
    } else {
        image_barrier(cmd, swap_image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_NONE, 0);
    }
    vkEndCommandBuffer(cmd);

    VkSemaphoreSubmitInfo wait = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    wait.semaphore = f->image_acquired;
    wait.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSemaphoreSubmitInfo signal = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    signal.semaphore = r->render_done[image_index];
    signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkCommandBufferSubmitInfo cmd_info = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    cmd_info.commandBuffer = cmd;
    VkSubmitInfo2 submit = {VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    submit.waitSemaphoreInfoCount = 1;
    submit.pWaitSemaphoreInfos = &wait;
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &cmd_info;
    submit.signalSemaphoreInfoCount = 1;
    submit.pSignalSemaphoreInfos = &signal;
    VkResult submitted = vkQueueSubmit2(r->queue, 1, &submit, f->fence);
    if (submitted != VK_SUCCESS) LOGE("vkQueueSubmit2 failed (%d)", (int)submitted);
    ring_end_frame(&r->uploader.ring, r->frame_slot);

    r->last_submitted_slot = r->frame_slot;
    r->has_submitted = true;
    r->present_image = image_index;
    r->present_pending = true;
    r->frame_slot = (r->frame_slot + 1) % r->frames_in_flight;
    r->frame_number += 1;
}

void renderer_present(Renderer* r) {
    if (!r->present_pending) return;
    r->present_pending = false;
    u32 image_index = r->present_image;
    VkPresentInfoKHR present = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &r->render_done[image_index];
    present.swapchainCount = 1;
    present.pSwapchains = &r->swapchain;
    present.pImageIndices = &image_index;
    VkResult presented = vkQueuePresentKHR(r->queue, &present);
    if (presented == VK_ERROR_OUT_OF_DATE_KHR || presented == VK_SUBOPTIMAL_KHR || r->acquire_suboptimal)
        r->swapchain_dirty = true;
    else if (presented != VK_SUCCESS)
        LOGE("vkQueuePresentKHR failed (%d)", (int)presented);
}

bool renderer_slot_done(Renderer* r, u32 slot) {
    return vkGetFenceStatus(r->device, r->frames[slot % MAX_FRAMES_IN_FLIGHT].fence) == VK_SUCCESS;
}

void renderer_wait_slot(Renderer* r, u32 slot) {
    vkWaitForFences(r->device, 1, &r->frames[slot % MAX_FRAMES_IN_FLIGHT].fence, VK_TRUE, UINT64_MAX);
}

void renderer_wait_last_frame(Renderer* r) {
    if (!r->has_submitted) return;
    vkWaitForFences(r->device, 1, &r->frames[r->last_submitted_slot].fence, VK_TRUE, UINT64_MAX);
}
