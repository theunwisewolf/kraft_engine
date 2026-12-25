#pragma once

#include <core/kraft_allocators.h>
#include <core/kraft_string.h>
#include <renderer/gpu/kraft_gpu.h>
#include <platform/kraft_window_types.h>

namespace kraft {

//
// --- GUI Only Code ---
//

#if defined(KRAFT_GUI_APP)

struct RendererOptions
{
    RendererBackendType backend = RENDERER_BACKEND_TYPE_VULKAN;
    bool                vsync = false;
    u16                 texture_cache_size = 512;
    u16                 max_materials = 1024;
    // Room for the properties of every material together, in bytes
    u32                 materials_buffer_size = KRAFT_SIZE_KB(256);
    // 1 for no MSAA, or 2, 4 or 8 samples; lowered to what the GPU supports
    u8                  msaa_samples = 1;
    GpuPreference       gpu_preference = GPU_PREFERENCE_DISCRETE;
    // A file in which the Vulkan backend remembers the driver of the chosen GPU, so later starts load only that driver
    // Without it, every installed driver is loaded at each start
    String8             gpu_driver_hint_path = {};
    // Lets RendererFrontend::CaptureNextFrame read frames back
    // It makes the swapchain's images copyable, which some drivers handle less efficiently
    bool                allow_frame_capture = false;
    // Stops frames from stretching while the window is resized; needs VK_EXT_swapchain_maintenance1
    // Off by default because it slows down every frame a little
    // text_drawing sample went from 5.26 ms to 5.49 ms on an RTX 5060 without vsync
    bool                present_one_to_one = false;
};

#endif

} // namespace kraft