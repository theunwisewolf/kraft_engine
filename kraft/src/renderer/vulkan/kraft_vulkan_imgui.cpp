#include "kraft_vulkan_imgui.h"
#include "vulkan/vulkan_core.h"

#include <imgui/backends/imgui_impl_glfw.h>
#include <imgui/backends/imgui_impl_vulkan.h>
#include <imgui/imgui.h>
#include <vulkan/vk_enum_string_helper.h>

#include <containers/kraft_array.h>
#include <core/kraft_asserts.h>
#include <core/kraft_string.h>
#include <platform/kraft_filesystem.h>
#include <platform/kraft_platform.h>
#include <platform/kraft_window.h>

namespace kraft::r {

namespace VulkanImgui {

// TODO: (amn) All of this code needs rework
static VkDescriptorPool ImGuiDescriptorPool;

// TODO (Amn): Improve this?
static void CheckVkResult(VkResult err) {
    if (err == 0)
        return;

    fprintf(stderr, "[vulkan] Error: VkResult = %s\n", string_VkResult(err));
    if (err < 0)
        abort();
}

struct ImguiBackendState
{
    Array<ImTextureID> textures_to_remove;
} State;

bool Init() {
    VkDescriptorPoolSize pool_sizes[] = {
        // { VK_DESCRIPTOR_TYPE_SAMPLER, 1000 },
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1000},
        // { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1000 },
        // { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1000 },
        // { VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 1000 },
        // { VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 1000 },
        // { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1000 },
        // { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1000 },
        // { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1000 },
        // { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 1000 },
        // { VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1000 }
    };

    VkDescriptorPoolCreateInfo pool_info = {};
    pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool_info.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    pool_info.maxSets = 1000 * IM_ARRAYSIZE(pool_sizes);
    pool_info.poolSizeCount = (u32)IM_ARRAYSIZE(pool_sizes);
    pool_info.pPoolSizes = pool_sizes;

    KRAFT_VK_CHECK(vkCreateDescriptorPool(g_vulkan_device.logical_device.handle, &pool_info, g_vulkan_device.allocation_callbacks, &ImGuiDescriptorPool));

    Window*     kraft_window = Platform::GetWindow();
    GLFWwindow* platform_window = kraft_window->PlatformWindowHandle;

    KASSERT(platform_window);

    ImGui_ImplGlfw_InitForVulkan(platform_window, true);
    ImGui_ImplVulkan_InitInfo init_info = {};
    init_info.Instance = g_vulkan_device.instance;
    init_info.PhysicalDevice = g_vulkan_device.physical_device.handle;
    init_info.Device = g_vulkan_device.logical_device.handle;
    init_info.QueueFamily = g_vulkan_device.physical_device.queue_family_info.graphics_queue_index;
    init_info.Queue = g_vulkan_device.logical_device.graphics_queue;
    init_info.PipelineCache = 0; // TODO: (amn) Pipeline cache
    init_info.DescriptorPool = ImGuiDescriptorPool;
    init_info.Subpass = 0;
    init_info.MinImageCount = g_vulkan_graphics.swapchain.image_count;
    init_info.ImageCount = g_vulkan_graphics.swapchain.image_count;
    init_info.MSAASamples = (VkSampleCountFlagBits)g_Renderer->settings->msaa_samples;
    init_info.Allocator = g_vulkan_device.allocation_callbacks;
    init_info.CheckVkResultFn = CheckVkResult;

#if KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    init_info.UseDynamicRendering = true;
    init_info.RenderPass = nullptr;

    static const u64 color_format_count = 1;
    const VkFormat   color_formats[color_format_count] = {
        g_vulkan_graphics.swapchain.format.format,
        // VK_FORMAT_A2B10G10R10_UNORM_PACK32, // HDR later
    };

    VkPipelineRenderingCreateInfo rendering_create_info = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering_create_info.colorAttachmentCount = color_format_count;
    rendering_create_info.pColorAttachmentFormats = color_formats;
    rendering_create_info.depthAttachmentFormat = g_vulkan_device.physical_device.depth_buffer_format;
    init_info.PipelineRenderingCreateInfo = rendering_create_info;
#else
    init_info.RenderPass = g_vulkan_main_pass.render_pass.handle;
#endif

    ImGui_ImplVulkan_Init(&init_info);

    return true;
}

bool BeginFrame() {
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplGlfw_NewFrame();

    return true;
}

bool EndFrame(ImDrawData* draw_data) {
    // Null when no frame was started, such as when the window is minimized
    if (g_vulkan_drawing.command_buffer) {
        ImGui_ImplVulkan_RenderDrawData(draw_data, g_vulkan_drawing.command_buffer);
    }

    return true;
}

ImTextureID AddTexture(Handle<Texture> texture_handle, Handle<TextureSampler> sampler_handle) {
    VulkanTexture*        texture = VulkanResourceManagerApi::GetTexture(texture_handle);
    VulkanTextureSampler* sampler = VulkanResourceManagerApi::GetTextureSampler(sampler_handle);

    return ImGui_ImplVulkan_AddTexture(sampler->sampler, texture->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

void RemoveTexture(ImTextureID texture_id) {
    State.textures_to_remove.Push(texture_id);
}

void PostFrameCleanup() {
    for (i32 i = 0; i < State.textures_to_remove.Size(); i++) {
        ImGui_ImplVulkan_RemoveTexture((VkDescriptorSet)State.textures_to_remove[i]);
    }

    State.textures_to_remove.Clear();
}

bool Destroy() {
    vkDeviceWaitIdle(g_vulkan_device.logical_device.handle);

    ImGui_ImplVulkan_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();

    vkDestroyDescriptorPool(g_vulkan_device.logical_device.handle, ImGuiDescriptorPool, g_vulkan_device.allocation_callbacks);

    return true;
}

} // namespace VulkanImgui
} // namespace kraft::r