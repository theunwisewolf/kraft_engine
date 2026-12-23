#pragma once

#include <renderer/vulkan/kraft_vulkan_resource_manager.cpp>

namespace kraft::r {

struct VulkanSwapchainExtensions
{
    VulkanOptionalExtension                          instance_extensions[2];
    VulkanOptionalExtension                          device_extensions[1];
    // Filled in by VulkanCreateDevice
    VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT maintenance_features;
};

[[maybe_unused]] static void VulkanAskForSwapchainExtensions(VulkanSwapchainExtensions* extensions, VulkanDeviceDescription* description) {
    *extensions = {};
    extensions->instance_extensions[0] = {.name = VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME};
    extensions->instance_extensions[1] = {.name = VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME, .instance_extension = VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME};
    extensions->maintenance_features = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT};
    extensions->device_extensions[0] = {
        .name = VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME,
        .instance_extension = VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME,
        .features = &extensions->maintenance_features,
    };

    description->optional_instance_extensions = extensions->instance_extensions;
    description->optional_instance_extension_count = KRAFT_C_ARRAY_SIZE(extensions->instance_extensions);
    description->optional_device_extensions = extensions->device_extensions;
    description->optional_device_extension_count = KRAFT_C_ARRAY_SIZE(extensions->device_extensions);
}

[[maybe_unused]] static bool VulkanSwapchainExtensionsEnabled(const VulkanSwapchainExtensions* extensions) {
    return extensions->device_extensions[0].enabled && extensions->maintenance_features.swapchainMaintenance1;
}

struct VulkanSwapchainDescription
{
    // The swapchain follows its size
    Window*          window;
    // Falls back to FIFO, which is always supported
    VkPresentModeKHR present_mode;
    // Falls back to the surface's first format
    VkFormat         format;
    // Up to KRAFT_RENDERER_MAX_FRAMES_IN_FLIGHT; 1 has the lowest input latency
    u32              frames_in_flight;
    // Needed to read frames back; costs some driver optimizations
    bool             allow_capture;
    // VK_EXT_swapchain_maintenance1 is enabled, which one to one presenting needs
    bool             swapchain_maintenance;
};

struct VulkanSwapchain
{
    VulkanSwapchainDescription description;
    VkSwapchainKHR             handle;
    VkSurfaceFormatKHR         format;
    VkPresentModeKHR           present_mode;
    // Can the swapchain get one to one? (Only if the renderer asked for it with swapchain_maintenance, the device has VK_EXT_swapchain_maintenance1 and the surface also supports this)
    bool                       one_to_one;
    // The images can be copied, and their format is one that can be read back
    bool                       capturable;
    VkExtent2D                 extent;
    u32                        image_count;
    VkImage                    images[KRAFT_VULKAN_MAX_SWAPCHAIN_IMAGES];
    VkImageView                image_views[KRAFT_VULKAN_MAX_SWAPCHAIN_IMAGES];
    // One per image, not per frame: the display may still be using the image when the frame slot comes around again
    VkSemaphore                render_finished[KRAFT_VULKAN_MAX_SWAPCHAIN_IMAGES];
    u32                        frame;
    u32                        image_index;
    VkSemaphore                image_available[KRAFT_RENDERER_MAX_FRAMES_IN_FLIGHT];
    // Signaled when the GPU finishes the slot's frame
    VkFence                    in_flight[KRAFT_RENDERER_MAX_FRAMES_IN_FLIGHT];
    // Already begun by VulkanBeginSwapchainFrame; the renderer ends it
    Handle<CommandBuffer>      command_buffers[KRAFT_RENDERER_MAX_FRAMES_IN_FLIGHT];

    // The next frame recreates the images
    bool out_of_date;
    // The next frame checks if the surface's size changed
    bool suboptimal;

    // True between VulkanBeginSwapchainFrame and VulkanPresentSwapchainFrame
    bool recording;

    // Called at the end of the 3D renderer's frame; render2d uses it to draw on top of the scene
    void (*overlay)(void* user, VkCommandBuffer command_buffer);
    void* overlay_user;
};

// For renderers that join the device; a surface can only have one swapchain
static VulkanSwapchain* g_vulkan_surface_swapchain = nullptr;

// During a drag the window changes size every few milliseconds, and the app can't rebuild the swapchain and draw a new frame that fast
// So for a moment the window is, say, 1300×800 while the last frame shown is still 1280×720, Vulkan leaves it to the driver how to fit
// that frame into the window, and most drivers stretch it
// Everything in the frame gets scaled by an odd factor, and each frame by a different one, so text and edges wobble for as long as the drag lasts
// To fix this VK_EXT_swapchain_maintenance1 lets a swapchain ask for "one to one" instead: don't scale the frame, show it pixel for pixel,
// pinned to the window's top-left corner
// The old frame then stays exactly where it was drawn until the next frame arrives
// The driver fills whatever part of the window it doesn't cover
static bool VulkanSurfacePresentsOneToOne(VkPresentModeKHR present_mode) {
    PFN_vkGetPhysicalDeviceSurfaceCapabilities2KHR get_capabilities =
        (PFN_vkGetPhysicalDeviceSurfaceCapabilities2KHR)vkGetInstanceProcAddr(g_vulkan_device.instance, "vkGetPhysicalDeviceSurfaceCapabilities2KHR");
    if (!get_capabilities) {
        return false;
    }

    VkSurfacePresentModeEXT mode = {VK_STRUCTURE_TYPE_SURFACE_PRESENT_MODE_EXT};
    mode.presentMode = present_mode;
    VkPhysicalDeviceSurfaceInfo2KHR info = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR};
    info.pNext = &mode;
    info.surface = g_vulkan_device.surface;
    VkSurfacePresentScalingCapabilitiesEXT scaling = {VK_STRUCTURE_TYPE_SURFACE_PRESENT_SCALING_CAPABILITIES_EXT};
    VkSurfaceCapabilities2KHR              capabilities = {VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR};
    capabilities.pNext = &scaling;
    if (get_capabilities(g_vulkan_device.physical_device.handle, &info, &capabilities) != VK_SUCCESS) {
        return false;
    }

    return (scaling.supportedPresentScaling & VK_PRESENT_SCALING_ONE_TO_ONE_BIT_EXT) && (scaling.supportedPresentGravityX & VK_PRESENT_GRAVITY_MIN_BIT_EXT) &&
           (scaling.supportedPresentGravityY & VK_PRESENT_GRAVITY_MIN_BIT_EXT);
}

static VkExtent2D VulkanSwapchainExtentFor(const VulkanSwapchain* swapchain, const VkSurfaceCapabilitiesKHR* capabilities) {
    VkExtent2D extent = capabilities->currentExtent;
    if (extent.width == 0xFFFFFFFF) {
        extent.width = (u32)swapchain->description.window->FramebufferWidth;
        extent.height = (u32)swapchain->description.window->FramebufferHeight;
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
// Returns false on failure, and the next VulkanBeginSwapchainFrame tries again
static bool VulkanCreateSwapchainImages(VulkanSwapchain* swapchain, const VkSurfaceCapabilitiesKHR* capabilities, VkExtent2D extent) {
    VkDevice device = g_vulkan_device.logical_device.handle;
    vkDeviceWaitIdle(device);
    VulkanDestroySwapchainImages(swapchain);
    swapchain->out_of_date = false;

    f64 start = Platform::GetAbsoluteTime();

    // One more than the frames in flight, so a frame can start while the display holds an image
    // Mailbox needs 3, or there's no free image to replace the waiting one with
    u32 image_count = swapchain->description.frames_in_flight + 1;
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
    if (replaced != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(device, replaced, g_vulkan_device.allocation_callbacks);
    }

    if (result != VK_SUCCESS) {
        swapchain->handle = VK_NULL_HANDLE;
        KERROR("[VulkanCreateSwapchain]: vkCreateSwapchainKHR failed at %ux%u (%d)", extent.width, extent.height, result);
        return false;
    }

    u32 driver_image_count = 0;
    vkGetSwapchainImagesKHR(device, swapchain->handle, &driver_image_count, nullptr);
    if (driver_image_count > KRAFT_VULKAN_MAX_SWAPCHAIN_IMAGES) {
        KERROR("[VulkanCreateSwapchain]: The driver made %u images, more than the %d a swapchain keeps", driver_image_count, KRAFT_VULKAN_MAX_SWAPCHAIN_IMAGES);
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
        KINFO("[VulkanCreateSwapchain]: %ux%u, %u images, %.1f ms%s", extent.width, extent.height, swapchain->image_count, elapsed_ms, swapchain->one_to_one ? ", shown one to one" : "");
    }

    return true;
}

// Creates the swapchain, and a fence, a semaphore and a command buffer for each frame in flight
// Call after VulkanCreateDevice
// A minimized window gets its images on the first frame it has a size
// Call VulkanDestroySwapchain even if this returns false
static bool VulkanCreateSwapchain(const VulkanSwapchainDescription* description, VulkanSwapchain* out) {
    KASSERT(description->frames_in_flight >= 1 && description->frames_in_flight <= KRAFT_RENDERER_MAX_FRAMES_IN_FLIGHT);

    *out = {};
    out->description = *description;

    VkPhysicalDevice physical_device = g_vulkan_device.physical_device.handle;
    VkSurfaceKHR     surface = g_vulkan_device.surface;
    VkDevice         device = g_vulkan_device.logical_device.handle;

    TempArena scratch = ScratchBegin(nullptr, 0);

    u32 format_count = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device, surface, &format_count, nullptr);
    if (format_count == 0) {
        ScratchEnd(scratch);
        KERROR("[VulkanCreateSwapchain]: The surface offers no formats");
        return false;
    }

    VkSurfaceFormatKHR* formats = ArenaPushArrayNoZero(scratch.arena, VkSurfaceFormatKHR, format_count);
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device, surface, &format_count, formats);
    out->format = formats[0];
    if (format_count == 1 && formats[0].format == VK_FORMAT_UNDEFINED) {
        // The surface takes any format
        out->format.format = description->format;
    } else {
        for (u32 i = 0; i < format_count; i++) {
            if (formats[i].format == description->format && formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
                out->format = formats[i];
                break;
            }
        }
    }

    u32 present_mode_count = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(physical_device, surface, &present_mode_count, nullptr);
    VkPresentModeKHR* present_modes = ArenaPushArrayNoZero(scratch.arena, VkPresentModeKHR, present_mode_count);
    vkGetPhysicalDeviceSurfacePresentModesKHR(physical_device, surface, &present_mode_count, present_modes);
    out->present_mode = VK_PRESENT_MODE_FIFO_KHR;
    for (u32 i = 0; i < present_mode_count; i++) {
        if (present_modes[i] == description->present_mode) {
            out->present_mode = description->present_mode;
            break;
        }
    }

    ScratchEnd(scratch);

    VkSurfaceCapabilitiesKHR capabilities;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_device, surface, &capabilities);

    // Captures are 4 bytes per pixel, so other formats can't be read back
    VkFormat format = out->format.format;
    bool     readable_format = format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_R8G8B8A8_UNORM || format == VK_FORMAT_R8G8B8A8_SRGB;
    out->capturable = description->allow_capture && readable_format && (capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    out->one_to_one = description->swapchain_maintenance && VulkanSurfacePresentsOneToOne(out->present_mode);

    VkSemaphoreCreateInfo semaphore_info = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkFenceCreateInfo     fence_info = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fence_info.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    for (u32 i = 0; i < description->frames_in_flight; i++) {
        KRAFT_VK_CHECK(vkCreateSemaphore(device, &semaphore_info, g_vulkan_device.allocation_callbacks, &out->image_available[i]));
        KRAFT_VK_CHECK(vkCreateFence(device, &fence_info, g_vulkan_device.allocation_callbacks, &out->in_flight[i]));
        out->command_buffers[i] = ResourceManager->CreateCommandBuffer({
            .DebugName = "SwapchainFrame",
            .CommandPool = g_vulkan_device.graphics_command_pool,
            .Primary = true,
        });
    }

    // So the first frame uses slot 0
    out->frame = description->frames_in_flight - 1;

    VkExtent2D extent = VulkanSwapchainExtentFor(out, &capabilities);
    if (extent.width > 0 && !VulkanCreateSwapchainImages(out, &capabilities, extent)) {
        return false;
    }

    // Showing the window sets this, but the swapchain is already the right size
    description->window->FramebufferResized = false;
    g_vulkan_surface_swapchain = out;
    return true;
}

// Destroys the swapchain and everything made for it; waits for the GPU
// Call before VulkanDestroyDevice; safe on a swapchain that's empty or only partly created
static void VulkanDestroySwapchain(VulkanSwapchain* swapchain) {
    VkDevice device = g_vulkan_device.logical_device.handle;
    if (device == VK_NULL_HANDLE) {
        return;
    }

    vkDeviceWaitIdle(device);
    VulkanDestroySwapchainImages(swapchain);
    if (swapchain->handle != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(device, swapchain->handle, g_vulkan_device.allocation_callbacks);
    }

    for (u32 i = 0; i < KRAFT_RENDERER_MAX_FRAMES_IN_FLIGHT; i++) {
        vkDestroySemaphore(device, swapchain->image_available[i], g_vulkan_device.allocation_callbacks);
        vkDestroyFence(device, swapchain->in_flight[i], g_vulkan_device.allocation_callbacks);
        if (swapchain->command_buffers[i]) {
            ResourceManager->DestroyCommandBuffer(swapchain->command_buffers[i]);
        }
    }

    if (g_vulkan_surface_swapchain == swapchain) {
        g_vulkan_surface_swapchain = nullptr;
    }

    *swapchain = {};
}

// Starts a frame: gets the next image and begins the slot's command buffer
// Waits for the GPU to finish this slot's last frame, so anything kept per slot can be reused
// *out_resized: the images were recreated, so recreate anything else that's the swapchain's size
// Returns false if there's nothing to draw into, such as when the window is minimized; skip the frame then
static bool VulkanBeginSwapchainFrame(VulkanSwapchain* swapchain, bool* out_resized) {
    *out_resized = false;

    VkDevice device = g_vulkan_device.logical_device.handle;
    swapchain->frame = (swapchain->frame + 1) % swapchain->description.frames_in_flight;
    VkFence  fence = swapchain->in_flight[swapchain->frame];
    VkResult result = vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
    if (result != VK_SUCCESS) {
        KERROR("[VulkanBeginSwapchainFrame]: Waiting for frame slot %u failed (%d)", swapchain->frame, result);
        return false;
    }

    // The GPU is done with this slot's memory
    ResourceManager->StartFrame(swapchain->frame);

    // Resize before drawing, so this frame already has the new size
    Window* window = swapchain->description.window;
    bool    window_resized = window->FramebufferResized || (u32)window->FramebufferWidth != swapchain->extent.width || (u32)window->FramebufferHeight != swapchain->extent.height;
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

            *out_resized = true;
        }
    }

    result = vkAcquireNextImageKHR(device, swapchain->handle, UINT64_MAX, swapchain->image_available[swapchain->frame], VK_NULL_HANDLE, &swapchain->image_index);
    if (result == VK_ERROR_OUT_OF_DATE_KHR) {
        // The surface changed again, so retry once with its new size
        VkSurfaceCapabilitiesKHR capabilities;
        vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g_vulkan_device.physical_device.handle, g_vulkan_device.surface, &capabilities);
        VkExtent2D extent = VulkanSwapchainExtentFor(swapchain, &capabilities);
        if (extent.width == 0 || !VulkanCreateSwapchainImages(swapchain, &capabilities, extent)) {
            return false;
        }

        *out_resized = true;
        result = vkAcquireNextImageKHR(device, swapchain->handle, UINT64_MAX, swapchain->image_available[swapchain->frame], VK_NULL_HANDLE, &swapchain->image_index);
    }

    if (result == VK_SUBOPTIMAL_KHR) {
        // The image still has to be presented, so check the size next frame
        swapchain->suboptimal = true;
    } else if (result != VK_SUCCESS) {
        swapchain->out_of_date = result == VK_ERROR_OUT_OF_DATE_KHR;
        KERROR("[VulkanBeginSwapchainFrame]: vkAcquireNextImageKHR failed (%d)", result);
        return false;
    }

    // Reset it only after getting an image, or a skipped frame would leave the next wait stuck
    vkResetFences(device, 1, &fence);

    VkCommandBufferBeginInfo begin_info = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    KRAFT_VK_CHECK(vkBeginCommandBuffer(VulkanResourceManagerApi::GetCommandBuffer(swapchain->command_buffers[swapchain->frame])->resource, &begin_info));
    swapchain->recording = true;
    return true;
}

// Records the barrier that makes the image ready to draw to
// Call before drawing to it; its old contents are lost, so clear it first
[[maybe_unused]] static void VulkanStartSwapchainDrawing(VulkanSwapchain* swapchain, VkCommandBuffer command_buffer) {
    VulkanImageBarrier(
        command_buffer,
        swapchain->images[swapchain->image_index],
        0,
        {
            // Has to match the stage VulkanPresentSwapchainFrame waits for the image in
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
}

// Records the barrier that makes the image ready to show
// Call after all drawing, before VulkanRecordSwapchainCapture and VulkanPresentSwapchainFrame
[[maybe_unused]] static void VulkanFinishSwapchainDrawing(VulkanSwapchain* swapchain, VkCommandBuffer command_buffer) {
    VulkanImageBarrier(
        command_buffer,
        swapchain->images[swapchain->image_index],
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
}

// Submits the frame's command buffers and shows its image
// The command buffers must be ended, and leave the image in VK_IMAGE_LAYOUT_PRESENT_SRC_KHR
// Returns false only if the submit fails; an out of date swapchain is recreated by the next frame
static bool VulkanPresentSwapchainFrame(VulkanSwapchain* swapchain, const VkCommandBuffer* command_buffers, u32 command_buffer_count) {
    swapchain->recording = false;

    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo         submit_info = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit_info.waitSemaphoreCount = 1;
    submit_info.pWaitSemaphores = &swapchain->image_available[swapchain->frame];
    submit_info.pWaitDstStageMask = &wait_stage;
    submit_info.commandBufferCount = command_buffer_count;
    submit_info.pCommandBuffers = command_buffers;
    submit_info.signalSemaphoreCount = 1;
    submit_info.pSignalSemaphores = &swapchain->render_finished[swapchain->image_index];
    VkResult result = vkQueueSubmit(g_vulkan_device.logical_device.graphics_queue, 1, &submit_info, swapchain->in_flight[swapchain->frame]);
    if (result != VK_SUCCESS) {
        KERROR("[VulkanPresentSwapchainFrame]: vkQueueSubmit failed (%d)", result);
        return false;
    }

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
        KERROR("[VulkanPresentSwapchainFrame]: vkQueuePresentKHR failed (%d)", result);
    }

    return true;
}

// Records a copy of the frame's image into a new buffer, for VulkanFinishSwapchainCapture
// Call once the image is in VK_IMAGE_LAYOUT_PRESENT_SRC_KHR
// Returns an invalid handle if the swapchain isn't capturable
static Handle<Buffer> VulkanRecordSwapchainCapture(VulkanSwapchain* swapchain, VkCommandBuffer command_buffer) {
    if (!swapchain->capturable) {
        KWARN("[VulkanRecordSwapchainCapture]: The frame can't be read back; the swapchain needs allow_capture, and a surface whose images can be copied");
        return Handle<Buffer>::Invalid();
    }

    Handle<Buffer> buffer = ResourceManager->CreateBuffer({
        .DebugName = "FrameCapture",
        .Size = (u64)swapchain->extent.width * swapchain->extent.height * 4,
        .UsageFlags = BUFFER_USAGE_FLAGS_TRANSFER_DST,
        .MemoryPropertyFlags = MEMORY_PROPERTY_FLAGS_HOST_VISIBLE | MEMORY_PROPERTY_FLAGS_HOST_COHERENT | MEMORY_PROPERTY_FLAGS_HOST_CACHED,
        .MapMemory = true,
    });

    VkImage image = swapchain->images[swapchain->image_index];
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
    vkCmdCopyImageToBuffer(command_buffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VulkanResourceManagerApi::GetBuffer(buffer)->handle, 1, &region);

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

    return buffer;
}

// Waits for the frame, copies its pixels from `buffer` to `capture`, and destroys `buffer`
// Call between VulkanPresentSwapchainFrame and the next VulkanBeginSwapchainFrame
// submitted: the result of VulkanPresentSwapchainFrame
// Frees the capture on failure, so FrameCaptureTake returns FRAME_CAPTURE_FAILED
static void VulkanFinishSwapchainCapture(VulkanSwapchain* swapchain, Handle<Buffer> buffer, bool submitted, FrameCapture* capture) {
    if (!buffer || !submitted) {
        if (buffer) {
            ResourceManager->DestroyBuffer(buffer);
        }

        FrameCaptureFree(capture);
        return;
    }

    VkResult result = vkWaitForFences(g_vulkan_device.logical_device.handle, 1, &swapchain->in_flight[swapchain->frame], VK_TRUE, UINT64_MAX);
    if (result == VK_SUCCESS) {
        VkFormat format = swapchain->format.format;
        b32      bgra = format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB;
        u32      width = swapchain->extent.width;
        u32      height = swapchain->extent.height;
        CopyFrameRowsToRgba(FrameCaptureAllocate(capture, width, height), ResourceManager->GetBufferData(buffer), (u64)width * 4, width, height, bgra);
    } else {
        KERROR("[VulkanFinishSwapchainCapture]: Waiting for the captured frame failed (%d)", result);
        FrameCaptureFree(capture);
    }

    ResourceManager->DestroyBuffer(buffer);
}

} // namespace kraft::r
