#include <renderer/gpu/kraft_gpu.cpp>
#include <renderer/kraft_resource_manager.cpp>

#if defined(KRAFT_PLATFORM_WINDOWS)
#if !defined(KRAFT_NO_VULKAN)
#include <renderer/gpu/kraft_gpu_vulkan.cpp>
#include <renderer/vulkan/kraft_vulkan_device.cpp>
#include <renderer/vulkan/kraft_vulkan_resource_manager.cpp>
#include <renderer/vulkan/kraft_vulkan_graphics_device.cpp>
#endif
#include <renderer/d3d11/kraft_d3d11_graphics_device.cpp>
#elif defined(KRAFT_PLATFORM_MACOS)
#include <renderer/metal/kraft_metal_graphics_device.mm>
#endif
#include "kraft_render2d.cpp"
