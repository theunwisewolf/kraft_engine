#include <vulkan/vulkan_core.h>

#include <volk/volk.h>
#include <vulkan/vulkan.h>

#include <GLFW/glfw3.h>

#include <kraft_includes.h>
#include <kraft_types.h>

#define KRAFT_VULKAN_MAX_BINDINGS 32
#define KRAFT_VULKAN_NUM_INBUILT_DESCRIPTOR_SETS 3
#define KRAFT_VULKAN_NUM_CUSTOM_DESCRIPTOR_SETS 4
#define KRAFT_VULKAN_MAX_DESCRIPTOR_SETS_PER_SHADER KRAFT_VULKAN_NUM_INBUILT_DESCRIPTOR_SETS + KRAFT_VULKAN_NUM_CUSTOM_DESCRIPTOR_SETS

// We use the first 4-bits of the texture id to figure out the sampler index
// So the max samplers allowed are 2^4
#define KRAFT_VULKAN_MAX_SAMPLERS_ALLOWED 16

namespace kraft::r {

struct VulkanDescriptorState
{
    u8 generations[KRAFT_VULKAN_MAX_SWAPCHAIN_IMAGES];
};

struct VulkanMaterialData
{
    u64                   instance_ubo_offset;
    VkDescriptorSet       local_descriptor_sets[KRAFT_VULKAN_MAX_SWAPCHAIN_IMAGES];
    VulkanDescriptorState descriptor_states[KRAFT_VULKAN_MAX_BINDINGS];
};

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

    ArenaAllocator* arena;

    // Global Data
    VkDescriptorPool global_descriptor_pool;

    // Every 3D pipeline starts with these sets
    // 0: global shader data, samplers and materials, pushed while drawing
    // 1: unused
    // 2: all textures (bindless)
    PipelineBinding        global_bindings[5];
    PipelineSet            global_sets[KRAFT_VULKAN_NUM_INBUILT_DESCRIPTOR_SETS];
    VkDescriptorSetLayout  descriptor_set_layouts[KRAFT_VULKAN_NUM_INBUILT_DESCRIPTOR_SETS];
    VkDescriptorSet        global_textures_descriptor_set;
    u8                     descriptor_set_layouts_count = 0;
    Handle<TextureSampler> default_texture_sampler;
};

struct VulkanShader
{
    // Every variant's layout is compatible, so this works for binding sets with any of them
    VkPipelineLayout pipeline_layout;
    // Only the shader's own sets, not the global ones
    VkDescriptorSet  descriptor_sets[KRAFT_VULKAN_NUM_CUSTOM_DESCRIPTOR_SETS];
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
    features12.descriptorBindingVariableDescriptorCount = true;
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

    g_context.default_texture_sampler = ResourceManager->CreateTextureSampler({});
    KASSERT(g_context.default_texture_sampler.IsInvalid() == false);

    // Global Descriptor Sets
    {
        // First, we create our descriptor pool
        // The bindless set alone needs KRAFT_RENDERER__MAX_GLOBAL_TEXTURES
        const u32            global_pool_size = 128 * KRAFT_RENDERER_MAX_FRAMES_IN_FLIGHT;
        VkDescriptorPoolSize pool_sizes[] = {
            {VK_DESCRIPTOR_TYPE_SAMPLER, global_pool_size},
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, global_pool_size},
            {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, global_pool_size + KRAFT_RENDERER__MAX_GLOBAL_TEXTURES},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, global_pool_size},
            {VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, global_pool_size},
            {VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, global_pool_size},
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, global_pool_size},
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, global_pool_size},
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, global_pool_size},
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, global_pool_size},
            {VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, global_pool_size},
        };

        VkDescriptorPoolCreateInfo descriptor_pool_create_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        descriptor_pool_create_info.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
        descriptor_pool_create_info.poolSizeCount = sizeof(pool_sizes) / sizeof(pool_sizes[0]);
        descriptor_pool_create_info.pPoolSizes = &pool_sizes[0];
        descriptor_pool_create_info.maxSets = global_pool_size * sizeof(pool_sizes) / sizeof(pool_sizes[0]);

        vkCreateDescriptorPool(g_vulkan_device.logical_device.handle, &descriptor_pool_create_info, g_vulkan_device.allocation_callbacks, &g_context.global_descriptor_pool);

        u32 max_sampler_count = KRAFT_VULKAN_MAX_SAMPLERS_ALLOWED;
        if (g_vulkan_device.physical_device.properties.limits.maxSamplerAllocationCount < KRAFT_VULKAN_MAX_SAMPLERS_ALLOWED) {
            max_sampler_count = g_vulkan_device.physical_device.properties.limits.maxSamplerAllocationCount;
            KWARN(
                "Renderer::Init: The device does not support the expected sampler allocation limit of %d (Only %d sampler allocations are supported)",
                KRAFT_VULKAN_MAX_SAMPLERS_ALLOWED,
                max_sampler_count
            );
        }

        // Set 0: global shader data, samplers and materials
        g_context.global_bindings[0] = {.binding = 0, .type = ResourceType::UniformBuffer, .count = 1, .stages = SHADER_STAGE_FLAGS_ALL};
        g_context.global_bindings[1] = {.binding = 1, .type = ResourceType::Sampler, .count = max_sampler_count, .stages = SHADER_STAGE_FLAGS_ALL};
        g_context.global_bindings[2] = {.binding = 2, .type = ResourceType::StorageBuffer, .count = 1, .stages = SHADER_STAGE_FLAGS_ALL};
        g_context.global_sets[0] = {.bindings = &g_context.global_bindings[0], .binding_count = 3, .push_descriptors = true};

        // Set 1: unused
        g_context.global_bindings[3] = {.binding = 0, .type = ResourceType::StorageBuffer, .count = 1, .stages = SHADER_STAGE_FLAGS_ALL};
        g_context.global_sets[1] = {.bindings = &g_context.global_bindings[3], .binding_count = 1};

        // Set 2: all textures
        g_context.global_bindings[4] = {.binding = 0, .type = ResourceType::Texture, .count = KRAFT_RENDERER__MAX_GLOBAL_TEXTURES, .stages = SHADER_STAGE_FLAGS_FRAGMENT};
        g_context.global_sets[2] = {.bindings = &g_context.global_bindings[4], .binding_count = 1, .bindless = true};

        for (u32 i = 0; i < KRAFT_VULKAN_NUM_INBUILT_DESCRIPTOR_SETS; i++) {
            g_context.descriptor_set_layouts[g_context.descriptor_set_layouts_count++] = VulkanCreateDescriptorSetLayout(g_context.global_sets[i]);
        }

        u32                                                texture_count = KRAFT_RENDERER__MAX_GLOBAL_TEXTURES;
        VkDescriptorSetVariableDescriptorCountAllocateInfo set_allocate_count_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_ALLOCATE_INFO};
        set_allocate_count_info.descriptorSetCount = 1;
        set_allocate_count_info.pDescriptorCounts = &texture_count;

        VkDescriptorSetAllocateInfo set_allocate_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        set_allocate_info.pNext = &set_allocate_count_info;
        set_allocate_info.descriptorPool = g_context.global_descriptor_pool;
        set_allocate_info.descriptorSetCount = 1;
        set_allocate_info.pSetLayouts = &g_context.descriptor_set_layouts[2];

        KRAFT_VK_CHECK(vkAllocateDescriptorSets(g_vulkan_device.logical_device.handle, &set_allocate_info, &g_context.global_textures_descriptor_set));
    }

    KSUCCESS("[VulkanRendererBackend::Init]: Backend init success!");

    return true;
}

bool VulkanRendererBackend::Shutdown() {
    vkDeviceWaitIdle(g_vulkan_device.logical_device.handle);

    vkDestroyDescriptorPool(g_vulkan_device.logical_device.handle, g_context.global_descriptor_pool, g_vulkan_device.allocation_callbacks);

    for (u32 i = 0; i < g_context.descriptor_set_layouts_count; i++) {
        vkDestroyDescriptorSetLayout(g_vulkan_device.logical_device.handle, g_context.descriptor_set_layouts[i], g_vulkan_device.allocation_callbacks);
    }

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

void VulkanRendererBackend::CreateRenderPipeline(Shader* shader) {
    TempArena                        scratch = ScratchBegin(0, 0);
    const shaderfx::ShaderEffect&    effect = shader->ShaderEffect;
    const PhysicalDeviceFormatSpecs& format_specs = ResourceManager->GetPhysicalDeviceFormatSpecs();

    // Group the bindings by set
    shaderfx::ResourceBinding bindings_by_set[KRAFT_VULKAN_MAX_DESCRIPTOR_SETS_PER_SHADER][KRAFT_VULKAN_MAX_BINDINGS_PER_SET] = {};
    u32                       max_set_number = 0;
    for (u32 i = 0; i < effect.global_resource_count; i++) {
        for (u32 j = 0; j < effect.global_resources[i].binding_count; j++) {
            const shaderfx::ResourceBinding& binding = effect.global_resources[i].bindings[j];
            bindings_by_set[binding.set][binding.binding] = binding;

            max_set_number = binding.set > max_set_number ? binding.set : max_set_number;
        }
    }

    for (u32 i = 0; i < effect.local_resource_count; i++) {
        for (u32 j = 0; j < effect.local_resources[i].binding_count; j++) {
            const shaderfx::ResourceBinding& binding = effect.local_resources[i].bindings[j];
            bindings_by_set[binding.set][binding.binding] = binding;

            max_set_number = binding.set > max_set_number ? binding.set : max_set_number;
        }
    }

    KASSERT(max_set_number < KRAFT_VULKAN_MAX_DESCRIPTOR_SETS_PER_SHADER);

    // Global sets come first
    PipelineSet sets[KRAFT_VULKAN_MAX_DESCRIPTOR_SETS_PER_SHADER] = {};
    u32         set_count = KRAFT_VULKAN_NUM_INBUILT_DESCRIPTOR_SETS;
    for (u32 set = 0; set < KRAFT_VULKAN_NUM_INBUILT_DESCRIPTOR_SETS; set++) {
        sets[set] = g_context.global_sets[set];
    }

    for (u32 set = KRAFT_VULKAN_NUM_INBUILT_DESCRIPTOR_SETS; set <= max_set_number; set++) {
        PipelineBinding* bindings = ArenaPushArray(scratch.arena, PipelineBinding, KRAFT_VULKAN_MAX_BINDINGS_PER_SET);
        u32              binding_count = 0;
        for (u32 binding_index = 0; binding_index < KRAFT_VULKAN_MAX_BINDINGS_PER_SET; binding_index++) {
            const shaderfx::ResourceBinding& binding = bindings_by_set[set][binding_index];
            if (binding.set == set) {
                bindings[binding_count++] = {.binding = binding.binding, .type = binding.type, .count = 1, .stages = (u64)binding.stage};
            }
        }

        sets[set] = {.bindings = bindings, .binding_count = binding_count};
        set_count = set + 1;
    }

    shader->PipelineCount = effect.variant_count;
    shader->Pipelines = (Handle<Pipeline>*)Malloc(sizeof(Handle<Pipeline>) * effect.variant_count, MEMORY_TAG_RENDERER, true);
    for (u32 v = 0; v < effect.variant_count; v++) {
        const shaderfx::VariantDefinition&     variant = effect.variants[v];
        const shaderfx::RenderStateDefinition* render_state = variant.render_state;

        PipelineShaderStage* stages = ArenaPushArray(scratch.arena, PipelineShaderStage, variant.shader_stage_count);
        for (u32 j = 0; j < variant.shader_stage_count; j++) {
            const shaderfx::VariantDefinition::ShaderDefinition& shader_def = variant.shader_stages[j];
            stages[j] = {.stage = shader_def.stage, .code = shader_def.code_fragment.code.ptr, .code_size = shader_def.code_fragment.code.count};
        }

        String8 debug_name = StringCat(scratch.arena, effect.name, String8Raw("_"));
        debug_name = StringCat(scratch.arena, debug_name, variant.name);
        debug_name = StringCat(scratch.arena, debug_name, String8Raw("Pipeline"));

        // The vertex shader reads vertices from a storage buffer, so there's no vertex input
        shader->Pipelines[v] = ResourceManager->CreatePipeline({
            .debug_name = (const char*)debug_name.ptr,
            .stages = stages,
            .stage_count = variant.shader_stage_count,
            .polygon_mode = render_state->polygon_mode,
            .cull_mode = render_state->cull_mode,
            .line_width = render_state->line_width,
            .depth_test = render_state->z_test_op,
            .depth_write = render_state->z_write_enable,
            .blend = variant.has_color_output && render_state->blend_enable,
            .blend_state = render_state->blend_mode,
            .color_format = variant.has_color_output ? format_specs.swapchain_format : Format::Count,
            .depth_format = variant.has_depth_output ? format_specs.depth_buffer_format : Format::Count,
            .sample_count = variant.msaa_samples > 0 ? (u32)variant.msaa_samples : (u32)g_context.options->msaa_samples,
            .sets = sets,
            .set_count = set_count,
            .push_constant_size = 128,
            .push_constant_stages = SHADER_STAGE_FLAGS_ALL,
        });
        KASSERT(shader->Pipelines[v]);
    }

    // Every variant's set layouts are compatible, so use the first one's
    VulkanShader*   internal_shader_data = (VulkanShader*)Malloc(sizeof(VulkanShader), MEMORY_TAG_RENDERER, true);
    VulkanPipeline* first_pipeline = VulkanResourceManagerApi::GetPipeline(shader->Pipelines[0]);
    internal_shader_data->pipeline_layout = first_pipeline->layout;
    for (u32 set = KRAFT_VULKAN_NUM_INBUILT_DESCRIPTOR_SETS; set < set_count; set++) {
        VkDescriptorSetAllocateInfo set_allocate_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        set_allocate_info.descriptorPool = g_context.global_descriptor_pool;
        set_allocate_info.descriptorSetCount = 1;
        set_allocate_info.pSetLayouts = &first_pipeline->set_layouts[set];
        vkAllocateDescriptorSets(g_vulkan_device.logical_device.handle, &set_allocate_info, &internal_shader_data->descriptor_sets[set - KRAFT_VULKAN_NUM_INBUILT_DESCRIPTOR_SETS]);
    }

    shader->RendererData = internal_shader_data;

    ScratchEnd(scratch);
}

void VulkanRendererBackend::DestroyRenderPipeline(Shader* shader) {
    if (shader->RendererData) {
        // The descriptor sets stay allocated, since the global pool can't free them one at a time
        for (u32 i = 0; i < shader->PipelineCount; i++) {
            ResourceManager->DestroyPipeline(shader->Pipelines[i]);
        }

        Free(shader->Pipelines, sizeof(Handle<Pipeline>) * shader->PipelineCount, MEMORY_TAG_RENDERER);
        Free(shader->RendererData, sizeof(VulkanShader), MEMORY_TAG_RENDERER);
        shader->Pipelines = nullptr;
        shader->PipelineCount = 0;
        shader->RendererData = 0;
    }
}

void VulkanRendererBackend::ApplyGlobalShaderProperties(Shader* shader, Handle<Buffer> ubo_buffer, Handle<Buffer> materials_buffer) {
    VulkanShader* shader_data = (VulkanShader*)shader->RendererData;

    VkBuffer               gpu_buffer = VulkanResourceManagerApi::GetBuffer(ubo_buffer)->handle;
    VkDescriptorBufferInfo global_data_buffer_info = {};
    global_data_buffer_info.buffer = gpu_buffer;
    global_data_buffer_info.offset = 0;
    global_data_buffer_info.range = VK_WHOLE_SIZE;

    u32                  count = 0;
    VkWriteDescriptorSet descriptor_write_info[3] = {};
    descriptor_write_info[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    descriptor_write_info[0].descriptorCount = 1;
    descriptor_write_info[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    descriptor_write_info[0].dstBinding = 0;
    descriptor_write_info[0].dstArrayElement = 0;
    descriptor_write_info[0].pBufferInfo = &global_data_buffer_info;
    count++;

    // Collect all active samplers into an array for binding
    VkSampler active_samplers[KRAFT_VULKAN_MAX_SAMPLERS_ALLOWED];
    u32       sampler_count = VulkanResourceManagerApi::GetActiveSamplers(active_samplers, KRAFT_VULKAN_MAX_SAMPLERS_ALLOWED);

    VkDescriptorImageInfo sampler_image_infos[KRAFT_VULKAN_MAX_SAMPLERS_ALLOWED];
    for (u32 i = 0; i < sampler_count; i++) {
        sampler_image_infos[i].sampler = active_samplers[i];
        sampler_image_infos[i].imageLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        sampler_image_infos[i].imageView = VK_NULL_HANDLE;
    }

    descriptor_write_info[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    descriptor_write_info[1].descriptorCount = sampler_count;
    descriptor_write_info[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    descriptor_write_info[1].dstBinding = 1;
    descriptor_write_info[1].dstArrayElement = 0;
    descriptor_write_info[1].pImageInfo = sampler_image_infos;
    count++;

    VulkanBuffer*          materials_gpu_buffer = VulkanResourceManagerApi::GetBuffer(materials_buffer);
    VkDescriptorBufferInfo materials_buffer_info = {};
    if (materials_gpu_buffer) {
        materials_buffer_info.buffer = materials_gpu_buffer->handle;
        materials_buffer_info.range = VK_WHOLE_SIZE;

        descriptor_write_info[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        descriptor_write_info[2].descriptorCount = 1;
        descriptor_write_info[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        descriptor_write_info[2].dstBinding = 2;
        descriptor_write_info[2].dstArrayElement = 0;
        descriptor_write_info[2].pBufferInfo = &materials_buffer_info;
        count++;
    }

    vkCmdPushDescriptorSetKHR(g_vulkan_drawing.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, shader_data->pipeline_layout, 0, count, &descriptor_write_info[0]);
    vkCmdBindDescriptorSets(g_vulkan_drawing.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, shader_data->pipeline_layout, 2, 1, &g_context.global_textures_descriptor_set, 0, nullptr);
}

void VulkanRendererBackend::UpdateTextures(Handle<Texture>* textures, u64 texture_count) {
    for (u32 i = 0; i < texture_count; i++) {
        VulkanTexture*        texture = VulkanResourceManagerApi::GetTexture(textures[i]);
        VkDescriptorImageInfo image_info = {};
        image_info.imageView = texture->view;
        image_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkWriteDescriptorSet write_descriptor_set = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write_descriptor_set.dstSet = g_context.global_textures_descriptor_set;
        write_descriptor_set.dstBinding = 0;
        write_descriptor_set.dstArrayElement = textures[i].GetIndex();
        write_descriptor_set.descriptorCount = 1;
        write_descriptor_set.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        write_descriptor_set.pImageInfo = &image_info;

        vkUpdateDescriptorSets(g_vulkan_device.logical_device.handle, 1, &write_descriptor_set, 0, nullptr);
    }
}

void VulkanRendererBackend::CmdSetCustomBuffer(Shader* shader, Handle<Buffer> buffer, u32 set_idx, u32 binding_idx) {
    VulkanShader* shader_data = (VulkanShader*)shader->RendererData;

    VkBuffer               buffer_handle = VulkanResourceManagerApi::GetBuffer(buffer)->handle;
    VkDescriptorBufferInfo info = {};
    info.buffer = buffer_handle;
    info.offset = 0;
    info.range = VK_WHOLE_SIZE;

    VkWriteDescriptorSet write_info = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write_info.descriptorCount = 1;
    write_info.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    write_info.dstBinding = binding_idx;
    write_info.pBufferInfo = &info;
    write_info.dstSet = shader_data->descriptor_sets[set_idx - KRAFT_VULKAN_NUM_INBUILT_DESCRIPTOR_SETS];

    vkUpdateDescriptorSets(g_vulkan_device.logical_device.handle, 1, &write_info, 0, 0);
    vkCmdBindDescriptorSets(
        g_vulkan_drawing.command_buffer,
        VK_PIPELINE_BIND_POINT_GRAPHICS,
        shader_data->pipeline_layout,
        set_idx,
        1,
        &shader_data->descriptor_sets[set_idx - KRAFT_VULKAN_NUM_INBUILT_DESCRIPTOR_SETS],
        0,
        nullptr
    );
}

} // namespace kraft::r
