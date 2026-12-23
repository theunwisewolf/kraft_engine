#pragma once

#include <core/kraft_core.h>

namespace kraft {

enum RendererBackendType : int
{
    RENDERER_BACKEND_TYPE_NONE,
    RENDERER_BACKEND_TYPE_VULKAN,
    RENDERER_BACKEND_TYPE_OPENGL,
    RENDERER_BACKEND_TYPE_D3D11,
    RENDERER_BACKEND_TYPE_METAL,

    RENDERER_BACKEND_TYPE_NUM_COUNT
};

enum GpuPreference : u8
{
    GPU_PREFERENCE_DISCRETE,
    GPU_PREFERENCE_INTEGRATED,
    // The GPU the monitor is connected to, so frames don't have to be copied between GPUs
    // Windows only; prefers the integrated GPU on other platforms, or if the monitor's GPU can't be found
    GPU_PREFERENCE_DISPLAY,
    // Direct3D's WARP, or a CPU Vulkan driver like lavapipe or SwiftShader
    GPU_PREFERENCE_SOFTWARE,
};

// Copies a frame's pixels into out_pixels as RGBA, with alpha set to 255
// rows: 4 bytes per pixel, BGRA if `bgra` is set, with row_pitch bytes from one row to the next
// out_pixels: needs width * height * 4 bytes
void CopyFrameRowsToRgba(u8* out_pixels, const u8* rows, u64 row_pitch, u32 width, u32 height, b32 bgra);

enum FrameCaptureStatus
{
    // The frame hasn't been drawn yet
    FRAME_CAPTURE_WAITING,
    FRAME_CAPTURE_TAKEN,
    // Nothing was asked for, or reading it back failed
    FRAME_CAPTURE_FAILED,
};

struct FrameCapture
{
    b32 asked;
    b32 drawn;
    // RGBA, top row first; null if reading back failed
    // Valid until the next FrameCaptureAsk or FrameCaptureFree
    u8* pixels;
    u32 width;
    u32 height;
};

// Captures the next frame; frees the pixels of the last capture
void               FrameCaptureAsk(FrameCapture* capture);
// Returns true if the frame that's ending should be read back
b32                FrameCaptureWanted(const FrameCapture* capture);
// Allocates the capture's pixels, width * height * 4 bytes, and frees the old ones
u8*                FrameCaptureAllocate(FrameCapture* capture, u32 width, u32 height);
// Marks the captured frame as drawn; call after it has ended, even if reading it back failed
void               FrameCaptureDrawn(FrameCapture* capture);
// Hands over the captured pixels, which `capture` still owns
// Returns FRAME_CAPTURE_WAITING until the frame is drawn, then gives it once
// After that it returns FRAME_CAPTURE_FAILED until the next FrameCaptureAsk
FrameCaptureStatus FrameCaptureTake(FrameCapture* capture, u8** out_pixels, u32* out_width, u32* out_height);
// Frees the pixels, and cancels a capture that hasn't happened yet
void               FrameCaptureFree(FrameCapture* capture);

} // namespace kraft
