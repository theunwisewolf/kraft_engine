#pragma once

#include <core/kraft_string.h>
#include <platform/kraft_window_types.h>

namespace kraft {

//
// --- GUI Only Code ---
//

#if defined(KRAFT_GUI_APP)

enum RendererBackendType : int
{
    RENDERER_BACKEND_TYPE_NONE,
    RENDERER_BACKEND_TYPE_VULKAN,
    RENDERER_BACKEND_TYPE_OPENGL,

    RENDERER_BACKEND_TYPE_NUM_COUNT
};

enum GpuPreference : u8
{
    GPU_PREFERENCE_DISCRETE,
    GPU_PREFERENCE_INTEGRATED,
    // The GPU the window's monitor is connected to, so frames aren't copied from another GPU to be shown
    GPU_PREFERENCE_DISPLAY,
    // A driver that draws on the CPU, such as lavapipe or SwiftShader, where one is installed
    GPU_PREFERENCE_SOFTWARE,
};

struct RendererOptions
{
    RendererBackendType backend = RENDERER_BACKEND_TYPE_VULKAN;
    bool                vsync = false;
    u16                 global_ubo_size_in_bytes = 128;
    u16                 texture_cache_size = 512;
    u16                 max_materials = 1024;
    // The most a single material's data can take, in bytes
    u16                 material_buffer_size = 64;
    // 1 for no MSAA, or 2, 4 or 8 samples
    u8                  msaa_samples = 1;
    GpuPreference       gpu_preference = GPU_PREFERENCE_DISCRETE;
    // A file in which the Vulkan backend remembers the driver of the chosen GPU, so later starts load only that driver
    // Without it, every installed driver is loaded at each start
    String8             gpu_driver_hint_path = {};
    // Lets RendererFrontend::CaptureNextFrame read frames back
    // It makes the swapchain's images copyable, which some drivers handle less efficiently
    bool                allow_frame_capture = false;
};

#endif

} // namespace kraft