#pragma once

#include <renderer/kraft_graphics_device.h>
#include <renderer/vulkan/kraft_vulkan_render_pass.cpp>
#include <renderer/vulkan/kraft_vulkan_resource_manager.cpp>

namespace kraft::r {

struct VulkanSwapchain
{
    // The swapchain follows its size
    Window*               window;
    u32                   frames_in_flight;
    VkSwapchainKHR        handle;
    VkSurfaceFormatKHR    format;
    VkPresentModeKHR      present_mode;
    // Can the swapchain get one to one? (Only if the renderer asked for it with present_one_to_one, the device has VK_EXT_swapchain_maintenance1 and the surface also supports this)
    bool                  one_to_one;
    // The images can be copied, and their format is one that can be read back
    bool                  capturable;
    VkExtent2D            extent;
    u32                   image_count;
    VkImage               images[KRAFT_VULKAN_MAX_SWAPCHAIN_IMAGES];
    VkImageView           image_views[KRAFT_VULKAN_MAX_SWAPCHAIN_IMAGES];
    // One per image, not per frame: the display may still be using the image when the frame slot comes around again
    VkSemaphore           render_finished[KRAFT_VULKAN_MAX_SWAPCHAIN_IMAGES];
    u32                   frame;
    u32                   image_index;
    VkSemaphore           image_available[KRAFT_RENDERER_MAX_FRAMES_IN_FLIGHT];
    // Signaled when the GPU finishes the slot's frame
    VkFence               in_flight[KRAFT_RENDERER_MAX_FRAMES_IN_FLIGHT];
    Handle<CommandBuffer> command_buffers[KRAFT_RENDERER_MAX_FRAMES_IN_FLIGHT];

    // The next frame recreates the images
    bool out_of_date;
    // The next frame checks if the surface's size changed
    bool suboptimal;

    // True between BeginFrame and EndFrame
    bool recording;
};

struct VulkanGraphics
{
    ArenaAllocator* arena;
    VulkanSwapchain swapchain;
    // Null when there's no overlay
    void (*draw_overlay)();
};

static VulkanGraphics g_vulkan_graphics;

struct VulkanDrawing
{
    VkCommandBuffer    command_buffer;
    VkPipelineLayout   pipeline_layout;
    VkShaderStageFlags push_constant_stages;
    // True between BeginDrawing and EndDrawing
    bool               started;
    // The textures being drawn into that shaders can read afterwards
    Handle<Texture>    sampled_targets[3];
    u32                sampled_target_count;
};

static VulkanDrawing g_vulkan_drawing;

static VkExtent2D VulkanSwapchainExtentFor(const VulkanSwapchain* swapchain, const VkSurfaceCapabilitiesKHR* capabilities) {
    VkExtent2D extent = capabilities->currentExtent;
    if (extent.width == 0xFFFFFFFF) {
        extent.width = (u32)swapchain->window->FramebufferWidth;
        extent.height = (u32)swapchain->window->FramebufferHeight;
    }

    if (extent.width == 0 || extent.height == 0) {
        return {0, 0};
    }

    extent.width = extent.width < capabilities->minImageExtent.width ? capabilities->minImageExtent.width : extent.width;
    extent.height = extent.height < capabilities->minImageExtent.height ? capabilities->minImageExtent.height : extent.height;
    extent.width = extent.width > capabilities->maxImageExtent.width ? capabilities->maxImageExtent.width : extent.width;
    extent.height = extent.height > capabilities->maxImageExtent.height ? capabilities->maxImageExtent.height : extent.height;

    return extent;
}

static void VulkanDestroySwapchainImages(VulkanSwapchain* swapchain) {
    VkDevice device = g_vulkan_device.logical_device.handle;
    for (u32 i = 0; i < swapchain->image_count; i++) {
        vkDestroyImageView(device, swapchain->image_views[i], g_vulkan_device.allocation_callbacks);
        vkDestroySemaphore(device, swapchain->render_finished[i], g_vulkan_device.allocation_callbacks);
        swapchain->images[i] = VK_NULL_HANDLE;
        swapchain->image_views[i] = VK_NULL_HANDLE;
        swapchain->render_finished[i] = VK_NULL_HANDLE;
    }

    swapchain->image_count = 0;
}

// Creates the swapchain at `extent`, with a view and a semaphore for each image
// Replaces the old swapchain and its images, if there are any, after waiting for the GPU to finish with them
// Returns false on failure, and the next BeginFrame tries again
static bool VulkanCreateSwapchainImages(VulkanSwapchain* swapchain, const VkSurfaceCapabilitiesKHR* capabilities, VkExtent2D extent) {
    VkDevice device = g_vulkan_device.logical_device.handle;
    vkDeviceWaitIdle(device);
    VulkanDestroySwapchainImages(swapchain);
    swapchain->out_of_date = false;

    f64 start = Platform::GetAbsoluteTime();

    // One more than the frames in flight, so a frame can start while the display holds an image
    // Mailbox needs 3, or there's no free image to replace the waiting one with
    u32 image_count = swapchain->frames_in_flight + 1;
    if (swapchain->present_mode == VK_PRESENT_MODE_MAILBOX_KHR && image_count < 3) {
        image_count = 3;
    }

    if (image_count < capabilities->minImageCount) {
        image_count = capabilities->minImageCount;
    }

    if (capabilities->maxImageCount > 0 && image_count > capabilities->maxImageCount) {
        image_count = capabilities->maxImageCount;
    }

    VkSwapchainCreateInfoKHR create_info = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    create_info.surface = g_vulkan_device.surface;
    create_info.minImageCount = image_count;
    create_info.imageFormat = swapchain->format.format;
    create_info.imageColorSpace = swapchain->format.colorSpace;
    create_info.imageExtent = extent;
    create_info.imageArrayLayers = 1;
    create_info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (swapchain->capturable) {
        create_info.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    }

    // Only shared if drawing and presenting use different queue families
    const VulkanQueueFamilyInfo* families = &g_vulkan_device.physical_device.queue_family_info;
    u32                          queue_families[2] = {(u32)families->graphics_queue_index, (u32)families->present_queue_index};
    if (queue_families[0] != queue_families[1]) {
        create_info.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
        create_info.queueFamilyIndexCount = 2;
        create_info.pQueueFamilyIndices = queue_families;
    } else {
        create_info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    }

    create_info.preTransform = capabilities->currentTransform;
    create_info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    create_info.presentMode = swapchain->present_mode;
    create_info.clipped = VK_TRUE;

    VkSwapchainPresentScalingCreateInfoEXT scaling = {VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_SCALING_CREATE_INFO_EXT};
    if (swapchain->one_to_one) {
        scaling.scalingBehavior = VK_PRESENT_SCALING_ONE_TO_ONE_BIT_EXT;
        scaling.presentGravityX = VK_PRESENT_GRAVITY_MIN_BIT_EXT;
        scaling.presentGravityY = VK_PRESENT_GRAVITY_MIN_BIT_EXT;
        create_info.pNext = &scaling;
    }

    // The driver can reuse parts of the old swapchain, which makes resizing faster
    // The old one has to be destroyed even if this fails
    VkSwapchainKHR replaced = swapchain->handle;
    create_info.oldSwapchain = replaced;
    VkResult result = vkCreateSwapchainKHR(device, &create_info, g_vulkan_device.allocation_callbacks, &swapchain->handle);
    vkDestroySwapchainKHR(device, replaced, g_vulkan_device.allocation_callbacks);
    if (result != VK_SUCCESS) {
        swapchain->handle = VK_NULL_HANDLE;
        KERROR("[VulkanCreateSwapchainImages]: vkCreateSwapchainKHR failed at %ux%u (%d)", extent.width, extent.height, result);
        return false;
    }

    u32 driver_image_count = 0;
    vkGetSwapchainImagesKHR(device, swapchain->handle, &driver_image_count, nullptr);
    if (driver_image_count > KRAFT_VULKAN_MAX_SWAPCHAIN_IMAGES) {
        KERROR("[VulkanCreateSwapchainImages]: The driver made %u images, more than the %d a swapchain keeps", driver_image_count, KRAFT_VULKAN_MAX_SWAPCHAIN_IMAGES);
        vkDestroySwapchainKHR(device, swapchain->handle, g_vulkan_device.allocation_callbacks);
        swapchain->handle = VK_NULL_HANDLE;
        return false;
    }

    swapchain->image_count = driver_image_count;
    vkGetSwapchainImagesKHR(device, swapchain->handle, &swapchain->image_count, swapchain->images);

    VkSemaphoreCreateInfo semaphore_info = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (u32 i = 0; i < swapchain->image_count; i++) {
        VkImageViewCreateInfo view_info = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view_info.image = swapchain->images[i];
        view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view_info.format = swapchain->format.format;
        view_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        view_info.subresourceRange.levelCount = 1;
        view_info.subresourceRange.layerCount = 1;
        KRAFT_VK_CHECK(vkCreateImageView(device, &view_info, g_vulkan_device.allocation_callbacks, &swapchain->image_views[i]));
        KRAFT_VK_CHECK(vkCreateSemaphore(device, &semaphore_info, g_vulkan_device.allocation_callbacks, &swapchain->render_finished[i]));
    }

    swapchain->extent = extent;

    // Resizing a window does this every frame, so after the first one only log the slow ones
    f64 elapsed_ms = (Platform::GetAbsoluteTime() - start) * 1000.0;
    if (replaced == VK_NULL_HANDLE || elapsed_ms > 50.0) {
        KINFO("[VulkanCreateSwapchainImages]: %ux%u, %u images, %.1f ms%s", extent.width, extent.height, swapchain->image_count, elapsed_ms, swapchain->one_to_one ? ", shown one to one" : "");
    }

    return true;
}

static void VulkanGraphicsShutdown() {
    VkDevice         device = g_vulkan_device.logical_device.handle;
    VulkanSwapchain* swapchain = &g_vulkan_graphics.swapchain;
    vkDeviceWaitIdle(device);

#if !KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    DestroyFramebuffers();
    vkDestroyRenderPass(device, g_vulkan_main_pass.render_pass.handle, g_vulkan_device.allocation_callbacks);
    g_vulkan_main_pass = {};
#endif

    // Init calls this too when it fails, so some of these may not exist
    VulkanDestroySwapchainImages(swapchain);
    vkDestroySwapchainKHR(device, swapchain->handle, g_vulkan_device.allocation_callbacks);
    for (u32 i = 0; i < swapchain->frames_in_flight; i++) {
        vkDestroySemaphore(device, swapchain->image_available[i], g_vulkan_device.allocation_callbacks);
        vkDestroyFence(device, swapchain->in_flight[i], g_vulkan_device.allocation_callbacks);
        ResourceManager->DestroyCommandBuffer(swapchain->command_buffers[i]);
    }

    VulkanDestroyDevice();
    DestroyArena(g_vulkan_graphics.arena);
    g_vulkan_graphics = {};
}

static bool VulkanGraphicsInit(const GraphicsDeviceDescription* description) {
    if (ResourceManager) {
        KERROR("[vk] Another renderer has already started a graphics API, and only one runs at a time");
        return false;
    }

    KASSERT(description->frames_in_flight >= 1 && description->frames_in_flight <= KRAFT_RENDERER_MAX_FRAMES_IN_FLIGHT);

    f64 init_start = Platform::GetAbsoluteTime();
    g_vulkan_graphics.arena = CreateArena({.ChunkSize = KRAFT_SIZE_KB(256), .Alignment = 64});

    // VulkanImageBarrier needs synchronization2
    VkPhysicalDeviceVulkan13Features features13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    VkPhysicalDeviceVulkan12Features features12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    features12.pNext = &features13;
    VkPhysicalDeviceFeatures2 features = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    features.pNext = &features12;

    const char*             required_device_extensions[2] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VulkanDeviceDescription device = {};
    device.window = description->window;
    device.api_version = VK_API_VERSION_1_3;
    device.gpu_preference = description->gpu_preference;
    device.gpu_driver_hint_path = description->vulkan_driver_hint_path;
    device.device_extensions = required_device_extensions;
    device.device_extension_count = 1;
    device.features = &features;
    device.enable_validation = description->enable_validation;
    device.texture_capacity = description->texture_capacity;

    if (description->features_3d) {
        features12.descriptorIndexing = true;
        features12.shaderSampledImageArrayNonUniformIndexing = true;
        features12.descriptorBindingSampledImageUpdateAfterBind = true;
        features12.descriptorBindingPartiallyBound = true;
        features12.runtimeDescriptorArray = true;
        features12.scalarBlockLayout = true;
        features12.bufferDeviceAddress = true;
        features.features.fragmentStoresAndAtomics = true;
        features.features.samplerAnisotropy = true;
        // Wireframe and debug lines
        device.optional_features.fillModeNonSolid = true;
        device.optional_features.wideLines = true;
        required_device_extensions[device.device_extension_count++] = VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME;
        device.compute = true;
        device.transfer = true;
        device.depth_buffer = true;
    }

    // One to one presenting needs VK_EXT_swapchain_maintenance1, which needs the two instance extensions
    // VulkanCreateDevice says which ones the machine has
    VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT maintenance_features = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT};
    VulkanOptionalExtension                          maintenance_instance_extensions[] = {
        {.name = VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME},
        {.name = VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME, .instance_extension = VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME},
    };
    VulkanOptionalExtension maintenance_extension = {
        .name = VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME,
        .instance_extension = VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME,
        .features = &maintenance_features,
    };
    if (description->present_one_to_one) {
        device.optional_instance_extensions = maintenance_instance_extensions;
        device.optional_instance_extension_count = KRAFT_C_ARRAY_SIZE(maintenance_instance_extensions);
        device.optional_device_extensions = &maintenance_extension;
        device.optional_device_extension_count = 1;
    }

    if (!VulkanCreateDevice(g_vulkan_graphics.arena, &device)) {
        DestroyArena(g_vulkan_graphics.arena);
        g_vulkan_graphics = {};
        return false;
    }

    f64 device_created = Platform::GetAbsoluteTime();

    VkPhysicalDevice physical_device = g_vulkan_device.physical_device.handle;
    VkDevice         logical_device = g_vulkan_device.logical_device.handle;
    VkSurfaceKHR     surface = g_vulkan_device.surface;
    VulkanSwapchain* swapchain = &g_vulkan_graphics.swapchain;
    swapchain->window = description->window;
    swapchain->frames_in_flight = description->frames_in_flight;

    // BGRA8, or the surface's first format
    TempArena scratch = ScratchBegin(nullptr, 0);
    u32       format_count = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device, surface, &format_count, nullptr);
    VkSurfaceFormatKHR* formats = ArenaPushArrayNoZero(scratch.arena, VkSurfaceFormatKHR, format_count);
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device, surface, &format_count, formats);
    for (u32 i = 0; i < format_count; i++) {
        if (i == 0 || (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM && formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)) {
            swapchain->format = formats[i];
        }
    }

    if (format_count == 1 && swapchain->format.format == VK_FORMAT_UNDEFINED) {
        // The surface takes any format
        swapchain->format.format = VK_FORMAT_B8G8R8A8_UNORM;
    }

    // FIFO is always supported
    VkPresentModeKHR wanted_mode = description->present_mode == 1 ? VK_PRESENT_MODE_MAILBOX_KHR : description->present_mode == 2 ? VK_PRESENT_MODE_IMMEDIATE_KHR : VK_PRESENT_MODE_FIFO_KHR;
    swapchain->present_mode = VK_PRESENT_MODE_FIFO_KHR;
    u32 present_mode_count = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(physical_device, surface, &present_mode_count, nullptr);
    VkPresentModeKHR* present_modes = ArenaPushArrayNoZero(scratch.arena, VkPresentModeKHR, present_mode_count);
    vkGetPhysicalDeviceSurfacePresentModesKHR(physical_device, surface, &present_mode_count, present_modes);
    for (u32 i = 0; i < present_mode_count; i++) {
        if (present_modes[i] == wanted_mode) {
            swapchain->present_mode = wanted_mode;
        }
    }

    ScratchEnd(scratch);

    // Clean up on failure, so another API can use the window
    if (FromVulkanFormat(swapchain->format.format) == Format::Count) {
        KERROR("[VulkanGraphicsInit]: None of the surface's %u formats can be drawn into with kraft; the first is %d", format_count, swapchain->format.format);
        VulkanGraphicsShutdown();
        return false;
    }

    VkSurfaceCapabilitiesKHR capabilities;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_device, surface, &capabilities);

    // Captures are 4 bytes per pixel, so other formats can't be read back
    VkFormat format = swapchain->format.format;
    bool     readable_format = format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_R8G8B8A8_UNORM || format == VK_FORMAT_R8G8B8A8_SRGB;
    swapchain->capturable = description->allow_capture && readable_format && (capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT);

    // During a drag the window changes size every few milliseconds, and the app can't rebuild the swapchain and draw a new frame that fast
    // So for a moment the window is, say, 1300×800 while the last frame shown is still 1280×720, Vulkan leaves it to the driver how to fit
    // that frame into the window, and most drivers stretch it
    // Everything in the frame gets scaled by an odd factor, and each frame by a different one, so text and edges wobble for as long as the drag lasts
    // To fix this VK_EXT_swapchain_maintenance1 lets a swapchain ask for "one to one" instead: don't scale the frame, show it pixel for pixel,
    // pinned to the window's top-left corner
    // The old frame then stays exactly where it was drawn until the next frame arrives
    // The driver fills whatever part of the window it doesn't cover
    if (maintenance_extension.enabled && maintenance_features.swapchainMaintenance1) {
        PFN_vkGetPhysicalDeviceSurfaceCapabilities2KHR get_capabilities =
            (PFN_vkGetPhysicalDeviceSurfaceCapabilities2KHR)vkGetInstanceProcAddr(g_vulkan_device.instance, "vkGetPhysicalDeviceSurfaceCapabilities2KHR");
        VkSurfacePresentModeEXT mode = {VK_STRUCTURE_TYPE_SURFACE_PRESENT_MODE_EXT};
        mode.presentMode = swapchain->present_mode;
        VkPhysicalDeviceSurfaceInfo2KHR info = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR};
        info.pNext = &mode;
        info.surface = surface;
        VkSurfacePresentScalingCapabilitiesEXT scaling = {VK_STRUCTURE_TYPE_SURFACE_PRESENT_SCALING_CAPABILITIES_EXT};
        VkSurfaceCapabilities2KHR              scaling_capabilities = {VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR};
        scaling_capabilities.pNext = &scaling;
        if (get_capabilities(physical_device, &info, &scaling_capabilities) == VK_SUCCESS) {
            swapchain->one_to_one = (scaling.supportedPresentScaling & VK_PRESENT_SCALING_ONE_TO_ONE_BIT_EXT) && (scaling.supportedPresentGravityX & VK_PRESENT_GRAVITY_MIN_BIT_EXT) &&
                                    (scaling.supportedPresentGravityY & VK_PRESENT_GRAVITY_MIN_BIT_EXT);
        }
    }

    VkSemaphoreCreateInfo semaphore_info = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkFenceCreateInfo     fence_info = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fence_info.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    for (u32 i = 0; i < swapchain->frames_in_flight; i++) {
        KRAFT_VK_CHECK(vkCreateSemaphore(logical_device, &semaphore_info, g_vulkan_device.allocation_callbacks, &swapchain->image_available[i]));
        KRAFT_VK_CHECK(vkCreateFence(logical_device, &fence_info, g_vulkan_device.allocation_callbacks, &swapchain->in_flight[i]));
        swapchain->command_buffers[i] = ResourceManager->CreateCommandBuffer({
            .DebugName = "SwapchainFrame",
            .CommandPool = g_vulkan_device.graphics_command_pool,
            .Primary = true,
        });
    }

    // So the first frame uses slot 0
    swapchain->frame = swapchain->frames_in_flight - 1;

    // A minimized window gets its images on the first frame it has a size
    VkExtent2D extent = VulkanSwapchainExtentFor(swapchain, &capabilities);
    if (extent.width > 0 && !VulkanCreateSwapchainImages(swapchain, &capabilities, extent)) {
        VulkanGraphicsShutdown();
        return false;
    }

    // Showing the window sets this, but the swapchain is already the right size
    description->window->FramebufferResized = false;

#if !KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    VulkanCreateRenderPass(swapchain->format.format, {0.10f, 0.10f, 0.10f, 1.0f}, {}, 1.0f, 0, &g_vulkan_main_pass.render_pass, true, "MainRenderPass");
#endif

    const VkPhysicalDeviceLimits& limits = g_vulkan_device.physical_device.properties.limits;
    g_vulkan_graphics_device.gpu = {
        .min_uniform_buffer_alignment = limits.minUniformBufferOffsetAlignment,
        .min_storage_buffer_alignment = limits.minStorageBufferOffsetAlignment,
        .supports_device_local_host_visible = g_vulkan_device.physical_device.supports_device_local_host_visible,
        .sample_counts = limits.framebufferColorSampleCounts & limits.framebufferDepthSampleCounts,
        .depth_format = FromVulkanFormat(g_vulkan_device.physical_device.depth_buffer_format),
    };

    f64 swapchain_created = Platform::GetAbsoluteTime();
    KINFO(
        "[vk] init %.1f ms: device %.1f, swapchain %.1f (%ux%u, %u images, present mode %d)",
        (swapchain_created - init_start) * 1000.0,
        (device_created - init_start) * 1000.0,
        (swapchain_created - device_created) * 1000.0,
        swapchain->extent.width,
        swapchain->extent.height,
        swapchain->image_count,
        (int)swapchain->present_mode
    );
    return true;
}

static bool VulkanGraphicsBeginFrame(GraphicsFrame* out_frame) {
    VkDevice         device = g_vulkan_device.logical_device.handle;
    VulkanSwapchain* swapchain = &g_vulkan_graphics.swapchain;

    // Wait for the GPU to finish this slot's last frame, so its memory can be used again
    swapchain->frame = (swapchain->frame + 1) % swapchain->frames_in_flight;
    VkFence  fence = swapchain->in_flight[swapchain->frame];
    VkResult result = vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
    if (result != VK_SUCCESS) {
        KERROR("[VulkanGraphicsBeginFrame]: Waiting for frame slot %u failed (%d)", swapchain->frame, result);
        return false;
    }

    ResourceManager->StartFrame(swapchain->frame);

    // Get an image, after resizing the swapchain if the window's size changed, so this frame already has the new size
    // The window can change again in between, so try twice
    Window* window = swapchain->window;
    bool    resized = false;
    for (u32 attempt = 0; attempt < 2; attempt++) {
        bool window_resized = window->FramebufferResized || (u32)window->FramebufferWidth != swapchain->extent.width || (u32)window->FramebufferHeight != swapchain->extent.height;
        if (swapchain->out_of_date || swapchain->suboptimal || swapchain->image_count == 0 || window_resized) {
            window->FramebufferResized = false;
            swapchain->suboptimal = false;

            // Dragging the window's edge reports the same size several times, so check the real size before recreating anything
            VkSurfaceCapabilitiesKHR capabilities;
            vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g_vulkan_device.physical_device.handle, g_vulkan_device.surface, &capabilities);
            VkExtent2D extent = VulkanSwapchainExtentFor(swapchain, &capabilities);
            if (extent.width == 0) {
                return false;
            }

            bool size_changed = extent.width != swapchain->extent.width || extent.height != swapchain->extent.height;
            if (swapchain->out_of_date || swapchain->image_count == 0 || size_changed) {
                if (!VulkanCreateSwapchainImages(swapchain, &capabilities, extent)) {
                    return false;
                }

                resized = true;
            }
        }

        result = vkAcquireNextImageKHR(device, swapchain->handle, UINT64_MAX, swapchain->image_available[swapchain->frame], VK_NULL_HANDLE, &swapchain->image_index);
        swapchain->out_of_date = result == VK_ERROR_OUT_OF_DATE_KHR;
        if (!swapchain->out_of_date) {
            break;
        }
    }

    if (result == VK_SUBOPTIMAL_KHR) {
        // The image still has to be presented, so check the size next frame
        swapchain->suboptimal = true;
    } else if (result != VK_SUCCESS) {
        KERROR("[VulkanGraphicsBeginFrame]: vkAcquireNextImageKHR failed (%d)", result);
        return false;
    }

    // Reset it only after getting an image, or a skipped frame would leave the next wait stuck
    vkResetFences(device, 1, &fence);

    VkCommandBuffer          command_buffer = VulkanResourceManagerApi::GetCommandBuffer(swapchain->command_buffers[swapchain->frame])->resource;
    VkCommandBufferBeginInfo begin_info = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    KRAFT_VK_CHECK(vkBeginCommandBuffer(command_buffer, &begin_info));
    g_vulkan_drawing.command_buffer = command_buffer;
    swapchain->recording = true;

#if KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    // Make the image ready to draw into; what it held is lost
    VulkanImageBarrier(
        command_buffer,
        swapchain->images[swapchain->image_index],
        0,
        {
            // Has to match the stage EndFrame's submit waits for the image in
            .src_stage_mask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            .dst_stage_mask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            .src_access_mask = 0,
            .dst_access_mask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            .old_layout = VK_IMAGE_LAYOUT_UNDEFINED,
            .new_layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .aspect_mask = VK_IMAGE_ASPECT_COLOR_BIT,
            .base_mip_level = 0,
            .level_count = 1,
        }
    );
#else
    if (resized) {
        DestroyFramebuffers();
    }
#endif

    *out_frame = {.width = swapchain->extent.width, .height = swapchain->extent.height, .fresh = resized};
    return true;
}

static bool VulkanGraphicsEndFrame(FrameCapture* capture, const PixelRect* changed, u32 changed_count) {
    (void)changed;
    (void)changed_count;

    VulkanSwapchain* swapchain = &g_vulkan_graphics.swapchain;
    VkCommandBuffer  command_buffer = g_vulkan_drawing.command_buffer;
    VkImage          image = swapchain->images[swapchain->image_index];

#if KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    if (g_vulkan_graphics.draw_overlay) {
        g_vulkan_graphics.draw_overlay();
    }

    // Make the image ready to show
    VulkanImageBarrier(
        command_buffer,
        image,
        0,
        {
            .src_stage_mask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            .dst_stage_mask = VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
            .src_access_mask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            .dst_access_mask = 0,
            .old_layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .new_layout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            .aspect_mask = VK_IMAGE_ASPECT_COLOR_BIT,
            .base_mip_level = 0,
            .level_count = 1,
        }
    );
#endif

    // Both ways of rendering leave the image in VK_IMAGE_LAYOUT_PRESENT_SRC_KHR here
    // For a capture, copy it into a buffer that's read below, once the GPU is done
    Handle<Buffer> capture_buffer = Handle<Buffer>::Invalid();
    if (capture && !swapchain->capturable) {
        KWARN("[VulkanGraphicsEndFrame]: The frame can't be read back; that needs allow_capture, and a surface whose images can be copied");
    } else if (capture) {
        capture_buffer = ResourceManager->CreateBuffer({
            .DebugName = "FrameCapture",
            .Size = (u64)swapchain->extent.width * swapchain->extent.height * 4,
            .UsageFlags = BUFFER_USAGE_FLAGS_TRANSFER_DST,
            .MemoryPropertyFlags = MEMORY_PROPERTY_FLAGS_HOST_VISIBLE | MEMORY_PROPERTY_FLAGS_HOST_COHERENT | MEMORY_PROPERTY_FLAGS_HOST_CACHED,
            .MapMemory = true,
        });

        VulkanImageBarrier(
            command_buffer,
            image,
            0,
            {
                .src_stage_mask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                .dst_stage_mask = VK_PIPELINE_STAGE_2_COPY_BIT,
                .src_access_mask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                .dst_access_mask = VK_ACCESS_2_TRANSFER_READ_BIT,
                .old_layout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                .new_layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                .aspect_mask = VK_IMAGE_ASPECT_COLOR_BIT,
                .base_mip_level = 0,
                .level_count = 1,
            }
        );

        VkBufferImageCopy region = {};
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.layerCount = 1;
        region.imageExtent = {swapchain->extent.width, swapchain->extent.height, 1};
        vkCmdCopyImageToBuffer(command_buffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VulkanResourceManagerApi::GetBuffer(capture_buffer)->handle, 1, &region);

        VulkanImageBarrier(
            command_buffer,
            image,
            0,
            {
                .src_stage_mask = VK_PIPELINE_STAGE_2_COPY_BIT,
                .dst_stage_mask = VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
                .src_access_mask = VK_ACCESS_2_TRANSFER_READ_BIT,
                .dst_access_mask = 0,
                .old_layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                .new_layout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                .aspect_mask = VK_IMAGE_ASPECT_COLOR_BIT,
                .base_mip_level = 0,
                .level_count = 1,
            }
        );

        VulkanMemoryBarrier(command_buffer, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
    }

    KRAFT_VK_CHECK(vkEndCommandBuffer(command_buffer));
    g_vulkan_drawing.command_buffer = VK_NULL_HANDLE;
    swapchain->recording = false;

    VkFence              fence = swapchain->in_flight[swapchain->frame];
    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo         submit_info = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit_info.waitSemaphoreCount = 1;
    submit_info.pWaitSemaphores = &swapchain->image_available[swapchain->frame];
    submit_info.pWaitDstStageMask = &wait_stage;
    submit_info.commandBufferCount = 1;
    submit_info.pCommandBuffers = &command_buffer;
    submit_info.signalSemaphoreCount = 1;
    submit_info.pSignalSemaphores = &swapchain->render_finished[swapchain->image_index];
    VkResult result = vkQueueSubmit(g_vulkan_device.logical_device.graphics_queue, 1, &submit_info, fence);
    bool     submitted = result == VK_SUCCESS;
    if (submitted) {
        VkPresentInfoKHR present_info = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        present_info.waitSemaphoreCount = 1;
        present_info.pWaitSemaphores = &swapchain->render_finished[swapchain->image_index];
        present_info.swapchainCount = 1;
        present_info.pSwapchains = &swapchain->handle;
        present_info.pImageIndices = &swapchain->image_index;
        result = vkQueuePresentKHR(g_vulkan_device.logical_device.present_queue, &present_info);
        if (result == VK_ERROR_OUT_OF_DATE_KHR) {
            swapchain->out_of_date = true;
        } else if (result == VK_SUBOPTIMAL_KHR) {
            swapchain->suboptimal = true;
        } else if (result != VK_SUCCESS) {
            KERROR("[VulkanGraphicsEndFrame]: vkQueuePresentKHR failed (%d)", result);
        }
    } else {
        KERROR("[VulkanGraphicsEndFrame]: vkQueueSubmit failed (%d)", result);
    }

    bool captured = false;
    if (submitted && capture_buffer) {
        result = vkWaitForFences(g_vulkan_device.logical_device.handle, 1, &fence, VK_TRUE, UINT64_MAX);
        captured = result == VK_SUCCESS;
        if (captured) {
            VkFormat format = swapchain->format.format;
            b32      bgra = format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB;
            u32      width = swapchain->extent.width;
            u32      height = swapchain->extent.height;
            CopyFrameRowsToRgba(FrameCaptureAllocate(capture, width, height), ResourceManager->GetBufferData(capture_buffer), (u64)width * 4, width, height, bgra);
        } else {
            KERROR("[VulkanGraphicsEndFrame]: Waiting for the captured frame failed (%d)", result);
        }
    }

    if (capture && !captured) {
        FrameCaptureFree(capture);
    }

    ResourceManager->DestroyBuffer(capture_buffer);
    return submitted;
}

static bool VulkanGraphicsSetOverlay(void (*draw)()) {
    if (g_vulkan_device.instance == VK_NULL_HANDLE) {
        return false;
    }

    g_vulkan_graphics.draw_overlay = draw;
    return true;
}

static bool VulkanGraphicsCurrentFrame(GraphicsFrame* out_frame) {
    const VulkanSwapchain* swapchain = &g_vulkan_graphics.swapchain;
    *out_frame = {.width = swapchain->extent.width, .height = swapchain->extent.height};
    return swapchain->recording;
}

static void VulkanGraphicsBeginDrawing(const DrawingDescription& description) {
    KASSERTM(!g_vulkan_drawing.started, "Call EndDrawing before drawing into something else");
    // No partial redraw on Vulkan yet
    KASSERT(description.area_count == 0);
    KASSERT(description.clear_color || !description.multisampled_color);
    g_vulkan_drawing.started = true;

    VkCommandBuffer command_buffer = g_vulkan_drawing.command_buffer;
    VkExtent2D      extent = {};
    if (description.into_frame) {
        extent = g_vulkan_graphics.swapchain.extent;
    } else {
        Texture* target = ResourceManager->GetTextureMetadata(description.color ? description.color : description.depth);
        extent = {(u32)target->width, (u32)target->height};
    }

#if KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    // Color, multisampled color, depth
    const Handle<Texture>     textures[] = {description.color, description.multisampled_color, description.depth};
    VkRenderingAttachmentInfo attachments[KRAFT_C_ARRAY_SIZE(textures)] = {};

    if (description.into_frame) {
        VulkanSwapchain* swapchain = &g_vulkan_graphics.swapchain;
        attachments[0] = {
            .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .imageView = swapchain->image_views[swapchain->image_index],
            .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .loadOp = description.clear_color ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        };

        if (!description.clear_color) {
            // The drawing before this one has to finish first
            VulkanMemoryBarrier(
                command_buffer,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT
            );
        }
    }

    // Make the textures ready to draw into
    for (u32 i = 0; i < KRAFT_C_ARRAY_SIZE(textures); i++) {
        if (!textures[i]) {
            continue;
        }

        VulkanTexture* vulkan_texture = VulkanResourceManagerApi::GetTexture(textures[i]);
        Texture*       texture = ResourceManager->GetTextureMetadata(textures[i]);
        bool           is_depth = texture->usage & TEXTURE_USAGE_FLAGS_DEPTH_STENCIL_ATTACHMENT;
        bool           is_sampled = texture->usage & TEXTURE_USAGE_FLAGS_SAMPLED;
        bool           clear = is_depth || description.clear_color;
        // Only sampled textures keep their contents
        KASSERT(clear || is_sampled);
        if (is_sampled) {
            g_vulkan_drawing.sampled_targets[g_vulkan_drawing.sampled_target_count++] = textures[i];
        }

        VkPipelineStageFlags2 stages = is_depth ? VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT : VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkAccessFlags2        read_access = is_depth ? VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT : VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT;
        VkAccessFlags2        write_access = is_depth ? VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT : VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        VulkanImageBarrier(
            command_buffer,
            vulkan_texture->image,
            0,
            {
                // The last frame may still be drawing into it or reading it
                .src_stage_mask = stages | (is_sampled ? VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT : 0),
                .dst_stage_mask = stages,
                .src_access_mask = write_access,
                .dst_access_mask = read_access | write_access,
                .old_layout = clear ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                .new_layout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
                .aspect_mask = GetImageAspectMask(texture->format),
                .base_mip_level = 0,
                .level_count = VK_REMAINING_MIP_LEVELS,
            }
        );

        attachments[i] = {
            .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .imageView = vulkan_texture->view,
            .imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
            .loadOp = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD,
            // Nothing else can read a texture that isn't sampled, so skip writing it to memory
            .storeOp = is_sampled ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE,
        };
    }

    VkRenderingAttachmentInfo* color = &attachments[0];
    if (description.multisampled_color) {
        color = &attachments[1];
        color->resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
        color->resolveImageView = attachments[0].imageView;
        color->resolveImageLayout = attachments[0].imageLayout;
    }

    if (description.clear_color) {
        color->clearValue.color = {{description.clear_color->r, description.clear_color->g, description.clear_color->b, description.clear_color->a}};
    }

    VkRenderingAttachmentInfo* depth = &attachments[2];
    depth->clearValue.depthStencil = {1.0f, 0};

    VkRenderingInfo rendering = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea = {.extent = extent},
        .layerCount = 1,
        .colorAttachmentCount = color->imageView ? 1u : 0u,
        .pColorAttachments = color,
        .pDepthAttachment = description.depth ? depth : nullptr,
    };
    vkCmdBeginRendering(command_buffer, &rendering);
#else
    VkClearValue clear_values[32] = {};
    if (description.clear_color) {
        clear_values[0].color = {{description.clear_color->r, description.clear_color->g, description.clear_color->b, description.clear_color->a}};
    }

    VkRenderPassBeginInfo info = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    info.renderArea.extent = extent;
    info.pClearValues = clear_values;
    if (description.into_frame) {
        VulkanSwapchain* swapchain = &g_vulkan_graphics.swapchain;
        if (g_vulkan_main_pass.framebuffers_depth != description.depth) {
            DestroyFramebuffers();
            for (u32 i = 0; i < swapchain->image_count; i++) {
                VkImageView             attachments[] = {swapchain->image_views[i], VulkanResourceManagerApi::GetTexture(description.depth)->view};
                VkFramebufferCreateInfo framebuffer_info = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
                framebuffer_info.renderPass = g_vulkan_main_pass.render_pass.handle;
                framebuffer_info.attachmentCount = KRAFT_C_ARRAY_SIZE(attachments);
                framebuffer_info.pAttachments = attachments;
                framebuffer_info.width = extent.width;
                framebuffer_info.height = extent.height;
                framebuffer_info.layers = 1;
                KRAFT_VK_CHECK(vkCreateFramebuffer(g_vulkan_device.logical_device.handle, &framebuffer_info, g_vulkan_device.allocation_callbacks, &g_vulkan_main_pass.framebuffers[i]));
            }

            g_vulkan_main_pass.framebuffers_depth = description.depth;
        }

        info.renderPass = g_vulkan_main_pass.render_pass.handle;
        info.framebuffer = g_vulkan_main_pass.framebuffers[swapchain->image_index];
    } else {
        VulkanRenderPass* render_pass = VulkanResourceManagerApi::GetRenderPass(description.render_pass);
        info.renderPass = render_pass->handle;
        info.framebuffer = render_pass->framebuffer.handle;
    }

    // The depth attachment is always the last one
    u32 color_count = description.into_frame || description.color ? 1 : 0;
    info.clearValueCount = color_count + (description.depth ? 1 : 0);
    if (description.depth) {
        clear_values[color_count].depthStencil = {1.0f, 0};
    }

    vkCmdBeginRenderPass(command_buffer, &info, VK_SUBPASS_CONTENTS_INLINE);
#endif

    VkViewport viewport = {0, 0, (f32)extent.width, (f32)extent.height, 0, 1};
    if (description.flip_y) {
        viewport.y = (f32)extent.height;
        viewport.height = -(f32)extent.height;
    }

    VkRect2D scissor = {{0, 0}, extent};
    vkCmdSetViewport(command_buffer, 0, 1, &viewport);
    vkCmdSetScissor(command_buffer, 0, 1, &scissor);
}

static void VulkanGraphicsEndDrawing() {
    KASSERT(g_vulkan_drawing.started);
    g_vulkan_drawing.started = false;

#if KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    vkCmdEndRendering(g_vulkan_drawing.command_buffer);

    // Let shaders read what was drawn
    for (u32 i = 0; i < g_vulkan_drawing.sampled_target_count; i++) {
        Handle<Texture> target = g_vulkan_drawing.sampled_targets[i];
        Texture*        texture = ResourceManager->GetTextureMetadata(target);
        bool            is_depth = texture->usage & TEXTURE_USAGE_FLAGS_DEPTH_STENCIL_ATTACHMENT;
        VulkanImageBarrier(
            g_vulkan_drawing.command_buffer,
            VulkanResourceManagerApi::GetTexture(target)->image,
            0,
            {
                .src_stage_mask = is_depth ? VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT : VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                .dst_stage_mask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                .src_access_mask = is_depth ? VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT : VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                .dst_access_mask = VK_ACCESS_2_SHADER_READ_BIT,
                .old_layout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
                .new_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                .aspect_mask = GetImageAspectMask(texture->format),
                .base_mip_level = 0,
                .level_count = VK_REMAINING_MIP_LEVELS,
            }
        );
    }

    g_vulkan_drawing.sampled_target_count = 0;
#else
    vkCmdEndRenderPass(g_vulkan_drawing.command_buffer);
#endif
}

static void VulkanGraphicsSetPipeline(Handle<Pipeline> handle) {
    VulkanPipeline* pipeline = VulkanResourceManagerApi::GetPipeline(handle);
    g_vulkan_drawing.pipeline_layout = pipeline->layout;
    g_vulkan_drawing.push_constant_stages = pipeline->push_constant_stages;
    vkCmdBindPipeline(g_vulkan_drawing.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->pipeline);
}

static void VulkanGraphicsSetConstants(const void* data, u32 size) {
    vkCmdPushConstants(g_vulkan_drawing.command_buffer, g_vulkan_drawing.pipeline_layout, g_vulkan_drawing.push_constant_stages, 0, size, data);
}

static void VulkanGraphicsSetVertexBuffer(BufferView vertices) {
    VkBuffer     buffer = VulkanResourceManagerApi::GetBuffer(vertices.GPUBuffer)->handle;
    VkDeviceSize offset = vertices.Offset;
    vkCmdBindVertexBuffers(g_vulkan_drawing.command_buffer, 0, 1, &buffer, &offset);
}

static void VulkanGraphicsSetIndexBuffer(BufferView indices) {
    vkCmdBindIndexBuffer(g_vulkan_drawing.command_buffer, VulkanResourceManagerApi::GetBuffer(indices.GPUBuffer)->handle, indices.Offset, VK_INDEX_TYPE_UINT32);
}

static void VulkanGraphicsSetBindGroup(Handle<BindGroup> handle) {
    VulkanBindGroup* bind_group = VulkanResourceManagerApi::GetBindGroup(handle);
    vkCmdBindDescriptorSets(g_vulkan_drawing.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, g_vulkan_drawing.pipeline_layout, bind_group->set_index, 1, &bind_group->set, 0, nullptr);
}

static void VulkanGraphicsSetBindings(u32 set_index, const BindGroupEntry* entries, u32 entry_count) {
    VkWriteDescriptorSet writes[KRAFT_RENDERER_MAX_BIND_GROUP_ENTRIES];
    VulkanDescriptorInfo infos[KRAFT_RENDERER_MAX_BIND_GROUP_ENTRIES];
    VulkanDescriptorWrites(VK_NULL_HANDLE, entries, entry_count, writes, infos);
    vkCmdPushDescriptorSetKHR(g_vulkan_drawing.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, g_vulkan_drawing.pipeline_layout, set_index, entry_count, writes);
}

static void VulkanGraphicsSetScissor(PixelRect rect) {
    VkRect2D scissor = {{rect.x, rect.y}, {(u32)rect.width, (u32)rect.height}};
    vkCmdSetScissor(g_vulkan_drawing.command_buffer, 0, 1, &scissor);
}

static void VulkanGraphicsDraw(u32 vertex_count, u32 first_vertex) {
    vkCmdDraw(g_vulkan_drawing.command_buffer, vertex_count, 1, first_vertex, 0);
}

static void VulkanGraphicsDrawIndexed(u32 index_count, u32 first_index) {
    vkCmdDrawIndexed(g_vulkan_drawing.command_buffer, index_count, 1, first_index, 0, 0);
}

static Format::Enum VulkanGraphicsFrameFormat() {
    return FromVulkanFormat(g_vulkan_graphics.swapchain.format.format);
}

static bool VulkanGraphicsIsVsynced() {
    return g_vulkan_graphics.swapchain.present_mode == VK_PRESENT_MODE_FIFO_KHR;
}

static const char* VulkanGraphicsGpuName() {
    return g_vulkan_device.gpu_name;
}

static const char* VulkanGraphicsApiName() {
    return "vulkan";
}

static const char* VulkanGraphicsApiTitle() {
    return "Vulkan";
}

GraphicsDevice g_vulkan_graphics_device = {
    .type = RENDERER_BACKEND_TYPE_VULKAN,
    .swizzles_textures = true,
    .supports_partial_redraw = false,
    .Init = VulkanGraphicsInit,
    .Shutdown = VulkanGraphicsShutdown,
    .WaitForFrame = nullptr,
    .BeginFrame = VulkanGraphicsBeginFrame,
    .EndFrame = VulkanGraphicsEndFrame,
    .AbandonFrame = nullptr,
    .ReadFrame = nullptr,
    .SetOverlay = VulkanGraphicsSetOverlay,
    .CurrentFrame = VulkanGraphicsCurrentFrame,
    .BeginDrawing = VulkanGraphicsBeginDrawing,
    .EndDrawing = VulkanGraphicsEndDrawing,
    .SetPipeline = VulkanGraphicsSetPipeline,
    .SetConstants = VulkanGraphicsSetConstants,
    .SetVertexBuffer = VulkanGraphicsSetVertexBuffer,
    .SetIndexBuffer = VulkanGraphicsSetIndexBuffer,
    .SetBindGroup = VulkanGraphicsSetBindGroup,
    .SetBindings = VulkanGraphicsSetBindings,
    .SetScissor = VulkanGraphicsSetScissor,
    .Draw = VulkanGraphicsDraw,
    .DrawIndexed = VulkanGraphicsDrawIndexed,
    .FrameFormat = VulkanGraphicsFrameFormat,
    .IsVsynced = VulkanGraphicsIsVsynced,
    .GpuName = VulkanGraphicsGpuName,
    .ApiName = VulkanGraphicsApiName,
    .ApiTitle = VulkanGraphicsApiTitle,
};

} // namespace kraft::r
