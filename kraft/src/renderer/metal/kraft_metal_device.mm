#pragma once

// MacTypes.h declares a global Rect and Point, as kraft_macos_cocoa.h says
#define Rect KraftMacTypesRect
#define Point KraftMacTypesPoint
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#define GLFW_EXPOSE_NATIVE_COCOA
#include <GLFW/glfw3native.h>
#undef Rect
#undef Point

#include <renderer/gpu/kraft_gpu.h>
#include <renderer/kraft_graphics_device.h>
#include <renderer/kraft_resource_manager.h>

namespace kraft::r {

struct MetalDevice
{
    id<MTLDevice>        device;
    id<MTLCommandQueue>  queue;
    char                 gpu_name[160];
    // Signaled when no frame is on the GPU
    dispatch_semaphore_t frame_done;
    // True between BeginFrame and EndFrame
    bool                 recording;
};

static MetalDevice g_metal_device;

static void MetalDestroyDevice() {
    [g_metal_device.queue release];
    [g_metal_device.device release];
    if (g_metal_device.frame_done) {
        dispatch_release(g_metal_device.frame_done);
    }

    g_metal_device = {};
}

static bool MetalCreateDevice(const GraphicsDeviceDescription* description) {
    if (description->enable_validation) {
        // Metal reads this when the device is created; API validation then stops the app at the first error
        setenv("MTL_DEBUG_LAYER", "1", 1);
    }

    // Find the GPU that fits gpu_preference; the default device would switch a Mac with two GPUs to the discrete one
    NSArray<id<MTLDevice>>* devices = MTLCopyAllDevices();
    for (id<MTLDevice> device in devices) {
        bool fits = (device.hasUnifiedMemory || device.isLowPower) == (description->gpu_preference != GPU_PREFERENCE_DISCRETE);
        if (!device.isRemovable && (!g_metal_device.device || fits)) {
            g_metal_device.device = device;
        }
    }

    [g_metal_device.device retain];
    [devices release];
    if (!g_metal_device.device) {
        KWARN("[metal] no GPU can draw the window");
        return false;
    }

    bool integrated = g_metal_device.device.hasUnifiedMemory || g_metal_device.device.isLowPower;
    kraft_snprintf(g_metal_device.gpu_name, sizeof(g_metal_device.gpu_name), "%s (%s)", g_metal_device.device.name.UTF8String, integrated ? "integrated" : "discrete");
    KINFO("[metal] gpu: %s%s", g_metal_device.gpu_name, description->enable_validation ? ", with API validation" : "");
    g_metal_device.queue = [g_metal_device.device newCommandQueue];
    g_metal_device.frame_done = dispatch_semaphore_create(1);
    return true;
}

// Waits for the GPU to finish the last frame
// No need to wait while recording, since BeginFrame already did
static void MetalWaitForGpu() {
    if (!g_metal_device.recording && g_metal_device.frame_done) {
        dispatch_semaphore_wait(g_metal_device.frame_done, DISPATCH_TIME_FOREVER);
        dispatch_semaphore_signal(g_metal_device.frame_done);
    }
}

} // namespace kraft::r
