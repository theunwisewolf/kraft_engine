#pragma once

#include <renderer/kraft_graphics_device.h>
#include <renderer/vulkan/kraft_vulkan_swapchain.cpp>

// For KRAFT_ENABLE_VK_DYNAMIC_RENDERING=0, which draws with VkRenderPass and VkFramebuffer objects
#if !KRAFT_ENABLE_VK_DYNAMIC_RENDERING
namespace kraft::r {

struct VulkanMainPass
{
    VulkanRenderPass render_pass;
    // One per swapchain image, with framebuffers_depth
    VkFramebuffer    framebuffers[KRAFT_VULKAN_MAX_SWAPCHAIN_IMAGES];
    Handle<Texture>  framebuffers_depth;
};

static VulkanMainPass g_vulkan_main_pass;

static void VulkanCreateRenderPass(VkFormat color_format, vec4 color, vec4 rect, f32 depth, u32 stencil, VulkanRenderPass* out, bool swapchain_target, const char* debug_name) {
    out->color = color;
    out->rect = rect;
    out->depth = depth;
    out->stencil = stencil;

    bool                    depth_attachment_required = (g_vulkan_device.physical_device.depth_buffer_format != VK_FORMAT_UNDEFINED);
    u32                     attachment_count = 1;
    VkAttachmentDescription attachment_descriptions[2] = {};

    VkAttachmentDescription color_attachment = {};
    color_attachment.format = color_format;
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
    for (VkFramebuffer& framebuffer : g_vulkan_main_pass.framebuffers) {
        vkDestroyFramebuffer(g_vulkan_device.logical_device.handle, framebuffer, g_vulkan_device.allocation_callbacks);
        framebuffer = VK_NULL_HANDLE;
    }

    g_vulkan_main_pass.framebuffers_depth = Handle<Texture>::Invalid();
}

static void VulkanBeginRenderPass(VkCommandBuffer command_buffer, const VulkanSwapchain* swapchain, const DrawingDescription& description, VkExtent2D extent) {
    VkClearValue clear_values[32] = {};
    if (description.clear_color) {
        clear_values[0].color = {{description.clear_color->r, description.clear_color->g, description.clear_color->b, description.clear_color->a}};
    }

    VkRenderPassBeginInfo info = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    info.renderArea.extent = extent;
    info.pClearValues = clear_values;
    if (description.into_frame) {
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
}

} // namespace kraft::r
#endif
