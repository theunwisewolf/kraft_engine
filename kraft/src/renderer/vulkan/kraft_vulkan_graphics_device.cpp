#pragma once

#include <renderer/kraft_graphics_device.h>
#include <renderer/vulkan/kraft_vulkan_swapchain.cpp>

namespace kraft::r {

// One frame in flight keeps input latency low
// Overlays use the 3D renderer's frames instead
#define KRAFT_VULKAN_GRAPHICS_FRAMES_IN_FLIGHT 1

struct VulkanGraphics
{
    // Null for an overlay, which uses the 3D renderer's device
    ArenaAllocator*  arena;
    // Points to own_swapchain, or to the 3D renderer's for an overlay
    VulkanSwapchain* swapchain;
    VulkanSwapchain  own_swapchain;

    // Null unless this is an overlay
    void (*draw_overlay)();
    // The overlay's vertices are only valid in the frame slot they were made in
    bool overlay_begun;
    u32  overlay_frame;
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

// Kept apart from g_vulkan_graphics because the 3D renderer draws with it too, and an overlay can come and go during its frames
static VulkanDrawing g_vulkan_drawing;

// Draws the overlay, if it began this frame; the 3D renderer calls it at the end of its frame
static void VulkanGraphicsDrawOverlay(void* user, VkCommandBuffer command_buffer) {
    (void)user;

    // If the overlay skipped this frame, its vertices are from an older one and may have been overwritten
    bool begun = g_vulkan_graphics.overlay_begun && g_vulkan_graphics.overlay_frame == g_vulkan_graphics.swapchain->frame;
    g_vulkan_graphics.overlay_begun = false;
    if (begun) {
        g_vulkan_drawing.command_buffer = command_buffer;
        g_vulkan_graphics.draw_overlay();
        g_vulkan_drawing.command_buffer = VK_NULL_HANDLE;
    }
}

static bool VulkanGraphicsInit(const GraphicsDeviceDescription* description) {
    if (description->draw_overlay) {
        VulkanSwapchain* host = g_vulkan_surface_swapchain;
        if (!host) {
            KERROR("[vk] There's no Vulkan renderer on the window to draw over");
            return false;
        }

        if (host->overlay) {
            KERROR("[vk] Something already draws over the window's frames");
            return false;
        }

        g_vulkan_device.user_count++;
        g_vulkan_graphics.swapchain = host;
        g_vulkan_graphics.draw_overlay = description->draw_overlay;
        host->overlay = VulkanGraphicsDrawOverlay;
        host->overlay_user = nullptr;
        KINFO("[vk] drawing over the frames of the Vulkan renderer on the window");
        return true;
    }

    if (ResourceManager) {
        KERROR("[vk] Another renderer has already started a graphics API, and only one runs at a time");
        return false;
    }

    f64 init_start = Platform::GetAbsoluteTime();
    g_vulkan_graphics.arena = CreateArena({.ChunkSize = KRAFT_SIZE_KB(256), .Alignment = 64});

    const char* required_device_extensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};

    // The 3D renderer uses dynamic rendering too, so pipelines made for one work with the other
    // VulkanImageBarrier needs synchronization2
    VkPhysicalDeviceVulkan13Features features13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    VkPhysicalDeviceFeatures2 features = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    features.pNext = &features13;

    VulkanDeviceDescription device = {};
    device.window = description->window;
    device.api_version = VK_API_VERSION_1_3;
    device.gpu_preference = description->gpu_preference;
    device.gpu_driver_hint_path = description->vulkan_driver_hint_path;
    device.device_extensions = required_device_extensions;
    device.device_extension_count = KRAFT_C_ARRAY_SIZE(required_device_extensions);
    device.features = &features;
    device.enable_validation = description->enable_validation;
    device.texture_capacity = description->texture_capacity;

    VulkanSwapchainExtensions swapchain_extensions;
    VulkanAskForSwapchainExtensions(&swapchain_extensions, &device);
    if (!VulkanCreateDevice(g_vulkan_graphics.arena, &device)) {
        DestroyArena(g_vulkan_graphics.arena);
        g_vulkan_graphics = {};
        return false;
    }

    f64 device_created = Platform::GetAbsoluteTime();

    VulkanSwapchainDescription swapchain = {
        .window = description->window,
        .present_mode = description->present_mode == 1   ? VK_PRESENT_MODE_MAILBOX_KHR
                        : description->present_mode == 2 ? VK_PRESENT_MODE_IMMEDIATE_KHR
                                                         : VK_PRESENT_MODE_FIFO_KHR,
        .format = VK_FORMAT_B8G8R8A8_UNORM,
        .frames_in_flight = KRAFT_VULKAN_GRAPHICS_FRAMES_IN_FLIGHT,
        .allow_capture = description->allow_capture,
        .swapchain_maintenance = VulkanSwapchainExtensionsEnabled(&swapchain_extensions),
    };

    // Clean up on failure, so another API can use the window
    g_vulkan_graphics.swapchain = &g_vulkan_graphics.own_swapchain;
    if (!VulkanCreateSwapchain(&swapchain, g_vulkan_graphics.swapchain)) {
        VulkanDestroySwapchain(g_vulkan_graphics.swapchain);
        VulkanDestroyDevice();
        DestroyArena(g_vulkan_graphics.arena);
        g_vulkan_graphics = {};
        return false;
    }

    f64 swapchain_created = Platform::GetAbsoluteTime();
    KINFO(
        "[vk] init %.1f ms: device %.1f, swapchain %.1f (%ux%u, %u images, present mode %d)",
        (swapchain_created - init_start) * 1000.0,
        (device_created - init_start) * 1000.0,
        (swapchain_created - device_created) * 1000.0,
        g_vulkan_graphics.swapchain->extent.width,
        g_vulkan_graphics.swapchain->extent.height,
        g_vulkan_graphics.swapchain->image_count,
        (int)g_vulkan_graphics.swapchain->present_mode
    );
    return true;
}

static void VulkanGraphicsShutdown() {
    if (!g_vulkan_graphics.swapchain) {
        return;
    }

    vkDeviceWaitIdle(g_vulkan_device.logical_device.handle);
    if (g_vulkan_graphics.draw_overlay) {
        // The 3D renderer may have already destroyed its swapchain
        if (g_vulkan_graphics.swapchain == g_vulkan_surface_swapchain) {
            g_vulkan_graphics.swapchain->overlay = nullptr;
        }
    } else {
        VulkanDestroySwapchain(g_vulkan_graphics.swapchain);
    }

    VulkanDestroyDevice();
    if (g_vulkan_graphics.arena) {
        DestroyArena(g_vulkan_graphics.arena);
    }

    g_vulkan_graphics = {};
}

static bool VulkanGraphicsBeginFrame(GraphicsFrame* out_frame) {
    VulkanSwapchain* swapchain = g_vulkan_graphics.swapchain;
    if (g_vulkan_graphics.draw_overlay) {
        // The 3D renderer hasn't started a frame, so there's nothing to draw on
        if (!swapchain->recording) {
            return false;
        }

        g_vulkan_graphics.overlay_begun = true;
        g_vulkan_graphics.overlay_frame = swapchain->frame;
    } else {
        bool resized = false;
        if (!VulkanBeginSwapchainFrame(swapchain, &resized)) {
            return false;
        }

        g_vulkan_drawing.command_buffer = VulkanResourceManagerApi::GetCommandBuffer(swapchain->command_buffers[swapchain->frame])->resource;
        VulkanStartSwapchainDrawing(swapchain, g_vulkan_drawing.command_buffer);
    }

    *out_frame = {.width = swapchain->extent.width, .height = swapchain->extent.height};
    return true;
}

static bool VulkanGraphicsEndFrame(FrameCapture* capture, const PixelRect* changed, u32 changed_count) {
    (void)changed;
    (void)changed_count;

    VulkanSwapchain* swapchain = g_vulkan_graphics.swapchain;
    if (g_vulkan_graphics.draw_overlay) {
        if (capture) {
            KWARN("[vk] An overlay can't capture frames, since they're the 3D renderer's; capture them with that renderer");
            FrameCaptureFree(capture);
        }

        return true;
    }

    VkCommandBuffer command_buffer = g_vulkan_drawing.command_buffer;
    VulkanFinishSwapchainDrawing(swapchain, command_buffer);

    Handle<Buffer> capture_buffer = capture ? VulkanRecordSwapchainCapture(swapchain, command_buffer) : Handle<Buffer>::Invalid();
    KRAFT_VK_CHECK(vkEndCommandBuffer(command_buffer));
    bool submitted = VulkanPresentSwapchainFrame(swapchain, &command_buffer, 1);
    if (capture) {
        VulkanFinishSwapchainCapture(swapchain, capture_buffer, submitted, capture);
    }

    g_vulkan_drawing.command_buffer = VK_NULL_HANDLE;
    ResourceManager->EndFrame(0);
    return submitted;
}

#if !KRAFT_ENABLE_VK_DYNAMIC_RENDERING
// In kraft_vulkan_backend.cpp
static void VulkanBeginRenderPass(const DrawingDescription& description, VkExtent2D extent);
#endif

static void VulkanGraphicsBeginDrawing(const DrawingDescription& description) {
    KASSERTM(!g_vulkan_drawing.started, "Call EndDrawing before drawing into something else");
    // No partial redraw on Vulkan yet
    KASSERT(description.area_count == 0);
    KASSERT(description.clear_color || !description.multisampled_color);
    g_vulkan_drawing.started = true;

    VkCommandBuffer command_buffer = g_vulkan_drawing.command_buffer;
    VkExtent2D      extent = {};
    if (description.into_frame) {
        extent = g_vulkan_surface_swapchain->extent;
    } else {
        Texture* target = ResourceManager->GetTextureMetadata(description.color ? description.color : description.depth);
        extent = {(u32)target->width, (u32)target->height};
    }

#if KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    // Color, multisampled color, depth
    const Handle<Texture>     textures[] = {description.color, description.multisampled_color, description.depth};
    VkRenderingAttachmentInfo attachments[KRAFT_C_ARRAY_SIZE(textures)] = {};

    if (description.into_frame) {
        VulkanSwapchain* swapchain = g_vulkan_surface_swapchain;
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
    VulkanBeginRenderPass(description, extent);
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
    return FromVulkanFormat(g_vulkan_graphics.swapchain->format.format);
}

static bool VulkanGraphicsIsVsynced() {
    return g_vulkan_graphics.swapchain->present_mode == VK_PRESENT_MODE_FIFO_KHR;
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
