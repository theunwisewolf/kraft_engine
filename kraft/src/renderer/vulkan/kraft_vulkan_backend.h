#pragma once

#include <core/kraft_core.h>

// Drivers usually make 2 to 4
#define KRAFT_VULKAN_MAX_SWAPCHAIN_IMAGES 8

namespace kraft {

struct RendererOptions;
struct ArenaAllocator;

namespace r {

struct VulkanContext;
struct GPUDevice;

struct VulkanRendererBackend
{
    static bool Init(ArenaAllocator* arena, RendererOptions* options);
    static bool Shutdown();

    // Misc
    static VulkanContext* Context();

    static void SetDeviceData(GPUDevice* device);
};

struct ResourceManager* CreateVulkanResourceManager(ArenaAllocator* arena, u32 texture_capacity);
void                    DestroyVulkanResourceManager(struct ResourceManager* resource_manager);

} // namespace r

} // namespace kraft