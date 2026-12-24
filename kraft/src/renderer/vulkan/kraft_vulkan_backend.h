#pragma once

#include <core/kraft_core.h>

// Drivers usually make 2 to 4
#define KRAFT_VULKAN_MAX_SWAPCHAIN_IMAGES 8

namespace kraft {

struct RendererOptions;
struct ArenaAllocator;
struct FrameCapture;

namespace r {

struct VulkanContext;
struct GraphicsFrame;
struct GPUDevice;

struct VulkanRendererBackend
{
    static bool Init(ArenaAllocator* arena, RendererOptions* options);
    static bool Shutdown();
    static bool BeginFrame(GraphicsFrame* out_frame);
    static bool EndFrame(FrameCapture* capture);

    // Misc
    static VulkanContext* Context();

    static void SetDeviceData(GPUDevice* device);
};

struct ResourceManager* CreateVulkanResourceManager(ArenaAllocator* arena, u32 texture_capacity);
void                    DestroyVulkanResourceManager(struct ResourceManager* resource_manager);

} // namespace r

} // namespace kraft