#pragma once

#include <renderer/kraft_graphics_device.h>
#include <renderer/vulkan/kraft_vulkan_render_pass.cpp>
#include <renderer/vulkan/kraft_vulkan_swapchain.cpp>

namespace kraft::r {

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

static void VulkanGraphicsShutdown() {
#if !KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    vkDeviceWaitIdle(g_vulkan_device.logical_device.handle);
    DestroyFramebuffers();
    vkDestroyRenderPass(g_vulkan_device.logical_device.handle, g_vulkan_main_pass.render_pass.handle, g_vulkan_device.allocation_callbacks);
    g_vulkan_main_pass = {};
#endif

    VulkanDestroySwapchain(&g_vulkan_graphics.swapchain);
    VulkanDestroyDevice();
    DestroyArena(g_vulkan_graphics.arena);
    g_vulkan_graphics = {};
}

static bool VulkanGraphicsInit(const GraphicsDeviceDescription* description) {
    if (ResourceManager) {
        KERROR("[vk] Another renderer has already started a graphics API, and only one runs at a time");
        return false;
    }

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

    VulkanSwapchainDescription swapchain = {
        .window = description->window,
        .present_mode = description->present_mode == 1   ? VK_PRESENT_MODE_MAILBOX_KHR
                        : description->present_mode == 2 ? VK_PRESENT_MODE_IMMEDIATE_KHR
                                                         : VK_PRESENT_MODE_FIFO_KHR,
        .frames_in_flight = description->frames_in_flight,
        .allow_capture = description->allow_capture,
        .swapchain_maintenance = maintenance_extension.enabled && maintenance_features.swapchainMaintenance1,
    };

    // Clean up on failure, so another API can use the window
    if (!VulkanCreateSwapchain(&swapchain, &g_vulkan_graphics.swapchain)) {
        VulkanGraphicsShutdown();
        return false;
    }

#if !KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    VulkanCreateRenderPass(g_vulkan_graphics.swapchain.format.format, {0.10f, 0.10f, 0.10f, 1.0f}, {}, 1.0f, 0, &g_vulkan_main_pass.render_pass, true, "MainRenderPass");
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
        g_vulkan_graphics.swapchain.extent.width,
        g_vulkan_graphics.swapchain.extent.height,
        g_vulkan_graphics.swapchain.image_count,
        (int)g_vulkan_graphics.swapchain.present_mode
    );
    return true;
}

static bool VulkanGraphicsBeginFrame(GraphicsFrame* out_frame) {
    VulkanSwapchain* swapchain = &g_vulkan_graphics.swapchain;
    bool             resized = false;
    if (!VulkanBeginSwapchainFrame(swapchain, &resized)) {
        return false;
    }

    g_vulkan_drawing.command_buffer = VulkanResourceManagerApi::GetCommandBuffer(swapchain->command_buffers[swapchain->frame])->resource;
#if KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    VulkanStartSwapchainDrawing(swapchain, g_vulkan_drawing.command_buffer);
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

#if KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    if (g_vulkan_graphics.draw_overlay) {
        g_vulkan_graphics.draw_overlay();
    }

    VulkanFinishSwapchainDrawing(swapchain, command_buffer);
#endif

    // Both ways of rendering leave the swapchain image in VK_IMAGE_LAYOUT_PRESENT_SRC_KHR here
    Handle<Buffer> capture_buffer = capture ? VulkanRecordSwapchainCapture(swapchain, command_buffer) : Handle<Buffer>::Invalid();
    KRAFT_VK_CHECK(vkEndCommandBuffer(command_buffer));
    bool submitted = VulkanPresentSwapchainFrame(swapchain, &command_buffer, 1);
    if (capture) {
        VulkanFinishSwapchainCapture(swapchain, capture_buffer, submitted, capture);
    }

    g_vulkan_drawing.command_buffer = VK_NULL_HANDLE;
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
    VulkanBeginRenderPass(command_buffer, &g_vulkan_graphics.swapchain, description, extent);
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
