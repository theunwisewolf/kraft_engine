#include <vulkan/vulkan_core.h>

#include <volk/volk.h>
#include <vulkan/vulkan.h>

#include <GLFW/glfw3.h>

#include <kraft_includes.h>
#include <kraft_types.h>

namespace kraft::r {

struct VulkanContext
{
    RendererOptions* options;
    VulkanSwapchain  swapchain;

#if !KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    VulkanRenderPass  main_render_pass;
    // One per swapchain image, with framebuffers_depth
    VkFramebuffer     framebuffers[KRAFT_VULKAN_MAX_SWAPCHAIN_IMAGES];
    Handle<Texture>   framebuffers_depth;
#endif
};

static VulkanContext g_context = {};

#if !KRAFT_ENABLE_VK_DYNAMIC_RENDERING
//
// Render passes
//

void VulkanCreateRenderPass(VulkanContext* context, vec4 color, vec4 rect, f32 depth, u32 stencil, VulkanRenderPass* out, bool swapchain_target, const char* debug_name) {
    out->color = color;
    out->rect = rect;
    out->depth = depth;
    out->stencil = stencil;

    bool                    depth_attachment_required = (g_vulkan_device.physical_device.depth_buffer_format != VK_FORMAT_UNDEFINED);
    u32                     attachment_count = 1;
    VkAttachmentDescription attachment_descriptions[2] = {};

    VkAttachmentDescription color_attachment = {};
    color_attachment.format = context->swapchain.format.format;
    color_attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color_attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color_attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color_attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color_attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    color_attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    color_attachment.finalLayout = swapchain_target ? VK_IMAGE_LAYOUT_PRESENT_SRC_KHR : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    color_attachment.flags = 0;
    attachment_descriptions[0] = color_attachment;

    VkAttachmentReference color_attachment_ref;
    color_attachment_ref.attachment = 0;
    color_attachment_ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentDescription depth_attachment = {};
    depth_attachment.format = g_vulkan_device.physical_device.depth_buffer_format;
    depth_attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth_attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    depth_attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth_attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth_attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    depth_attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    depth_attachment.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth_attachment.flags = 0;

    VkAttachmentReference depth_attachment_ref;
    depth_attachment_ref.attachment = 1;
    depth_attachment_ref.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkSubpassDescription subpass = {};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &color_attachment_ref;
    if (depth_attachment_required) {
        subpass.pDepthStencilAttachment = &depth_attachment_ref;
        attachment_descriptions[1] = depth_attachment;
        attachment_count++;
    }

    int                 subpass_dependencies_count = 0;
    VkSubpassDependency dependencies[5];
    if (swapchain_target) {
        VkSubpassDependency color_pass_dependency = {
            .srcSubpass = VK_SUBPASS_EXTERNAL,
            .dstSubpass = 0,
            .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            .srcAccessMask = 0,
            .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .dependencyFlags = 0,
        };

        dependencies[subpass_dependencies_count++] = color_pass_dependency;

        // https://github.com/KhronosGroup/Vulkan-Docs/wiki/Synchronization-Examples#first-render-pass-writes-to-a-depth-attachment-second-render-pass-re-uses-the-same-depth-attachment
        VkSubpassDependency depth_pass_dependency = {
            .srcSubpass = VK_SUBPASS_EXTERNAL,
            .dstSubpass = 0,
            .srcStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, // Both stages might have access the depth-buffer, so need both in src/dstStageMask
            .dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            .dependencyFlags = 0,
        };

        dependencies[subpass_dependencies_count++] = depth_pass_dependency;
    } else {
        VkSubpassDependency color_pass_dependency_1 = {
            .srcSubpass = VK_SUBPASS_EXTERNAL,
            .dstSubpass = 0,
            .srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            .srcAccessMask = VK_ACCESS_NONE_KHR,
            .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            .dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT,
        };

        VkSubpassDependency color_passdependency_2 = {
            .srcSubpass = 0,
            .dstSubpass = VK_SUBPASS_EXTERNAL,
            .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT,
            .dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT,
        };

        VkSubpassDependency depth_pass_dependency_1;
        depth_pass_dependency_1.srcSubpass = VK_SUBPASS_EXTERNAL;
        depth_pass_dependency_1.dstSubpass = 0;
        depth_pass_dependency_1.srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        depth_pass_dependency_1.dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        depth_pass_dependency_1.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        depth_pass_dependency_1.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        depth_pass_dependency_1.dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;

        VkSubpassDependency depth_pass_dependency_2;
        depth_pass_dependency_2.srcSubpass = 0;
        depth_pass_dependency_2.dstSubpass = VK_SUBPASS_EXTERNAL;
        depth_pass_dependency_2.srcStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        depth_pass_dependency_2.dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        depth_pass_dependency_2.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        depth_pass_dependency_2.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        depth_pass_dependency_2.dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;

        dependencies[subpass_dependencies_count++] = color_pass_dependency_1;
        dependencies[subpass_dependencies_count++] = color_passdependency_2;
        dependencies[subpass_dependencies_count++] = depth_pass_dependency_1;
        dependencies[subpass_dependencies_count++] = depth_pass_dependency_2;
    }

    VkRenderPassCreateInfo create_info = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    create_info.attachmentCount = attachment_count;
    create_info.pAttachments = attachment_descriptions;
    create_info.dependencyCount = subpass_dependencies_count;
    create_info.pDependencies = dependencies;
    create_info.subpassCount = 1;
    create_info.pSubpasses = &subpass;

    KRAFT_VK_CHECK(vkCreateRenderPass(g_vulkan_device.logical_device.handle, &create_info, g_vulkan_device.allocation_callbacks, &out->handle));
    KRAFT_RENDERER_SET_OBJECT_NAME(out->handle, VK_OBJECT_TYPE_RENDER_PASS, debug_name);
}

// Destroys the main pass's framebuffers; BeginDrawing makes new ones
static void DestroyFramebuffers() {
    for (VkFramebuffer& framebuffer : g_context.framebuffers) {
        vkDestroyFramebuffer(g_vulkan_device.logical_device.handle, framebuffer, g_vulkan_device.allocation_callbacks);
        framebuffer = VK_NULL_HANDLE;
    }

    g_context.framebuffers_depth = Handle<Texture>::Invalid();
}

static void VulkanBeginRenderPass(const DrawingDescription& description, VkExtent2D extent) {
    VkClearValue clear_values[32] = {};
    if (description.clear_color) {
        clear_values[0].color = {{description.clear_color->r, description.clear_color->g, description.clear_color->b, description.clear_color->a}};
    }

    VkRenderPassBeginInfo info = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    info.renderArea.extent = extent;
    info.pClearValues = clear_values;
    if (description.into_frame) {
        if (g_context.framebuffers_depth != description.depth) {
            DestroyFramebuffers();
            VulkanSwapchain* swapchain = &g_context.swapchain;
            for (u32 i = 0; i < swapchain->image_count; i++) {
                VkImageView             attachments[] = {swapchain->image_views[i], VulkanResourceManagerApi::GetTexture(description.depth)->view};
                VkFramebufferCreateInfo framebuffer_info = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
                framebuffer_info.renderPass = g_context.main_render_pass.handle;
                framebuffer_info.attachmentCount = KRAFT_C_ARRAY_SIZE(attachments);
                framebuffer_info.pAttachments = attachments;
                framebuffer_info.width = extent.width;
                framebuffer_info.height = extent.height;
                framebuffer_info.layers = 1;
                KRAFT_VK_CHECK(vkCreateFramebuffer(g_vulkan_device.logical_device.handle, &framebuffer_info, g_vulkan_device.allocation_callbacks, &g_context.framebuffers[i]));
            }

            g_context.framebuffers_depth = description.depth;
        }

        info.renderPass = g_context.main_render_pass.handle;
        info.framebuffer = g_context.framebuffers[g_context.swapchain.image_index];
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

    vkCmdBeginRenderPass(g_vulkan_drawing.command_buffer, &info, VK_SUBPASS_CONTENTS_INLINE);
}
#endif

//
// Backend
//

static struct ResourceManager* g_resource_manager = nullptr;

VulkanContext* VulkanRendererBackend::Context() {
    return &g_context;
}

void VulkanRendererBackend::SetDeviceData(GPUDevice* device) {
    VkPhysicalDeviceProperties* device_properties = &g_vulkan_device.physical_device.properties;
    device->min_storage_buffer_alignment = device_properties->limits.minStorageBufferOffsetAlignment;
    device->min_uniform_buffer_alignment = device_properties->limits.minUniformBufferOffsetAlignment;
    device->supports_device_local_host_visible = g_vulkan_device.physical_device.supports_device_local_host_visible;
}

bool VulkanRendererBackend::Init(ArenaAllocator* arena, RendererOptions* renderer_options) {
    g_context = VulkanContext{
        .options = renderer_options,
    };

    Window* window = Platform::GetWindow();

    // Bindless textures, buffer device addresses and dynamic rendering
    VkPhysicalDeviceVulkan13Features features13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;

    VkPhysicalDeviceVulkan12Features features12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    features12.pNext = &features13;
    features12.descriptorIndexing = true;
    features12.shaderSampledImageArrayNonUniformIndexing = true;
    features12.descriptorBindingSampledImageUpdateAfterBind = true;
    features12.descriptorBindingPartiallyBound = true;
    features12.runtimeDescriptorArray = true;
    features12.scalarBlockLayout = true;
    features12.bufferDeviceAddress = true;

    VkPhysicalDeviceVulkan11Features features11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
    features11.pNext = &features12;

    VkPhysicalDeviceFeatures2 features = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    features.pNext = &features11;
    features.features.fragmentStoresAndAtomics = true;
    features.features.samplerAnisotropy = true;

    const char* device_extensions[] = {
        VK_KHR_SWAPCHAIN_EXTENSION_NAME,
        VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME,
    };

    VulkanDeviceDescription device_description = {};
    device_description.window = window;
    device_description.api_version = VK_API_VERSION_1_3;
    device_description.gpu_preference = renderer_options->gpu_preference;
    device_description.gpu_driver_hint_path = renderer_options->gpu_driver_hint_path;
    device_description.compute = true;
    device_description.transfer = true;
    device_description.depth_buffer = true;
    device_description.device_extensions = device_extensions;
    device_description.device_extension_count = KRAFT_C_ARRAY_SIZE(device_extensions);
    device_description.features = &features;
    // Wireframe and debug lines
    device_description.optional_features.fillModeNonSolid = true;
    device_description.optional_features.wideLines = true;
#if defined(KRAFT_RENDERER_DEBUG)
    device_description.enable_validation = true;
#endif
    // Texture handles are used as indices into the bindless array
    device_description.texture_capacity = KRAFT_RENDERER__MAX_GLOBAL_TEXTURES;

    // Only needed for present_one_to_one
    VulkanSwapchainExtensions swapchain_extensions = {};
    if (renderer_options->present_one_to_one) {
        VulkanAskForSwapchainExtensions(&swapchain_extensions, &device_description);
    }

    if (!VulkanCreateDevice(arena, &device_description)) {
        g_context = {};
        return false;
    }

    g_resource_manager = ResourceManager;

    //
    // Create all rendering resources
    //

    VulkanSwapchainDescription swapchain_description = {
        .window = window,
        .present_mode = renderer_options->vsync ? VK_PRESENT_MODE_FIFO_KHR : VK_PRESENT_MODE_MAILBOX_KHR,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .frames_in_flight = 2,
        .allow_capture = renderer_options->allow_frame_capture,
        .swapchain_maintenance = renderer_options->present_one_to_one && VulkanSwapchainExtensionsEnabled(&swapchain_extensions),
    };

    if (!VulkanCreateSwapchain(&swapchain_description, &g_context.swapchain)) {
        VulkanDestroySwapchain(&g_context.swapchain);
        VulkanDestroyDevice();
        g_resource_manager = nullptr;
        g_context = {};

        return false;
    }

    // After the swapchain exists, since its image format is chosen when it's created
    PhysicalDeviceFormatSpecs format_specs = {
        .swapchain_format = FromVulkanFormat(g_context.swapchain.format.format),
        .depth_buffer_format = FromVulkanFormat(g_vulkan_device.physical_device.depth_buffer_format),
    };

    if (format_specs.depth_buffer_format == Format::Count) {
        KFATAL("Unsupported depth buffer format %d", g_vulkan_device.physical_device.depth_buffer_format);
    }

    if (format_specs.swapchain_format == Format::Count) {
        KFATAL("Unsupported swapchain image format %d", g_context.swapchain.format.format);
    }

    g_resource_manager->SetPhysicalDeviceFormatSpecs(format_specs);

    // As many samples as the GPU supports, up to what was asked for
    {
        const VkPhysicalDeviceLimits& limits = g_vulkan_device.physical_device.properties.limits;
        VkSampleCountFlags            supported = limits.framebufferColorSampleCounts & limits.framebufferDepthSampleCounts;
        u8                            sample_count = 8;
        while (sample_count > 1 && (sample_count > renderer_options->msaa_samples || !(supported & sample_count))) {
            sample_count /= 2;
        }

        renderer_options->msaa_samples = sample_count;
        if (sample_count > 1) {
            KINFO("[VulkanRendererBackend::Init]: MSAA enabled with %dx samples", (int)sample_count);
        }
    }

#if !KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    VulkanCreateRenderPass(&g_context, {0.10f, 0.10f, 0.10f, 1.0f}, {}, 1.0f, 0, &g_context.main_render_pass, true, "MainRenderPass");
#endif

    KSUCCESS("[VulkanRendererBackend::Init]: Backend init success!");

    return true;
}

bool VulkanRendererBackend::Shutdown() {
    vkDeviceWaitIdle(g_vulkan_device.logical_device.handle);

#if !KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    DestroyFramebuffers();
    vkDestroyRenderPass(g_vulkan_device.logical_device.handle, g_context.main_render_pass.handle, g_vulkan_device.allocation_callbacks);
#endif

    VulkanDestroySwapchain(&g_context.swapchain);

    // Also destroys everything the ResourceManager made
    VulkanDestroyDevice();
    g_resource_manager = nullptr;

    return true;
}

bool VulkanRendererBackend::BeginFrame(GraphicsFrame* out_frame) {
    VulkanSwapchain* swapchain = &g_context.swapchain;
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

    *out_frame = {.width = swapchain->extent.width, .height = swapchain->extent.height};
    return true;
}

bool VulkanRendererBackend::EndFrame(FrameCapture* capture) {
    VulkanSwapchain* swapchain = &g_context.swapchain;
    VkCommandBuffer  command_buffer = g_vulkan_drawing.command_buffer;

#if KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    // render2d draws its overlay here
    if (swapchain->overlay) {
        swapchain->overlay(swapchain->overlay_user, command_buffer);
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

    return submitted;
}

} // namespace kraft::r
