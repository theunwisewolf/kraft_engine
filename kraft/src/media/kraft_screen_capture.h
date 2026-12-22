#pragma once

#include <media/kraft_media_base.h>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11Texture2D;
struct IDXGIOutputDuplication;

namespace kraft {

#define KRAFT_SCREEN_MAX_OUTPUTS 16

enum ScreenPixelFormat {
    SCREEN_PIXEL_FORMAT_NONE,
    SCREEN_PIXEL_FORMAT_BGRA8,
    SCREEN_PIXEL_FORMAT_RGBA16_FLOAT,

    // A full-size brightness (Y) plane, then a half-size color (UV) plane; video range, BT.709 colors
    // The format the Mac's screen capture asks ScreenCaptureKit for
    SCREEN_PIXEL_FORMAT_NV12,
};

// A display that shows part of the desktop
// On the Mac, `output_index` is its CGDirectDisplayID, x and y are in points and width and height in pixels.
struct ScreenOutput {
    u32 adapter_index;
    u32 output_index;
    char adapter_name[128];
    char output_name[32];
    i32 x;
    i32 y;
    u32 width;
    u32 height;
    u32 bits_per_color;

    // Windows composes the desktop on this display in HDR
    b32 hdr;

    // In nits, as the display reports them
    f32 min_luminance;
    f32 max_luminance;
    f32 max_full_frame_luminance;

    // Its top left corner is the desktop's origin
    b32 primary;
};

#if defined(KRAFT_PLATFORM_WINDOWS)
struct ScreenCapture {
    // The caller's, and not released by ScreenCaptureClose
    ID3D11Device* device;
    IDXGIOutputDuplication* duplication;
    ID3D11Texture2D* frame_texture;
    ScreenOutput output;
    ScreenPixelFormat pixel_format;
    u32 width;
    u32 height;
    f64 seconds_per_tick;
    b32 holds_frame;
};
#else
// A display captured through ScreenCaptureKit, which hands each new image to an object of the capture's on a queue
// of its own
// The latest waits there until ScreenCaptureAcquire takes it
struct ScreenCapture {
    // Objective-C objects and CoreVideo buffers, kept as plain pointers so that C++ can hold the struct

    // SCStream
    void* stream;

    // the object ScreenCaptureKit hands images to
    void* receiver;

    // dispatch_queue_t they arrive on
    void* queue;

    // CVPixelBufferRef acquired and not yet released
    void* held;

    // For passing images from the receiver, on `queue`, to ScreenCaptureAcquire, on the caller's thread
    // `mutex` guards latest, latest_seconds, latest_unseen and stopped; `arrived` is signalled after each change
    Mutex mutex;
    Semaphore arrived;

    // CVPixelBufferRef
    void* latest;
    f64 latest_seconds;
    b32 latest_unseen;
    b32 stopped;

    ScreenOutput output;
    ScreenPixelFormat pixel_format;
    u32 width;
    u32 height;
    b32 holds_frame;
};
#endif

enum ScreenCaptureStatus {
    SCREEN_CAPTURE_FRAME,
    SCREEN_CAPTURE_TIMEOUT,
    // The desktop changed under the capture (a mode switch, the lock screen, a full-screen program): open it again
    SCREEN_CAPTURE_LOST,
    SCREEN_CAPTURE_FAILED,
};

struct ScreenFrame {
#if defined(KRAFT_PLATFORM_WINDOWS)
    // On the capture's device, and valid until ScreenCaptureRelease or the next ScreenCaptureAcquire
    ID3D11Texture2D* texture;
#else
    // A CVPixelBufferRef in SCREEN_PIXEL_FORMAT_NV12, valid until ScreenCaptureRelease or the next ScreenCaptureAcquire
    void* pixel_buffer;
#endif

    // When Windows put this image on the display, on Platform::GetAbsoluteTime's clock;
    // 0 when only the pointer moved and the image is the one before
    f64 present_seconds;
    f64 acquired_seconds;

    // How many images Windows composed since the last acquire; above 1 means some were never seen
    u32 accumulated_frames;
};

const char* ScreenPixelFormatName(ScreenPixelFormat format);

// Returns how many displays were written to `outputs`
u32 ScreenListOutputs(ScreenOutput* outputs, u32 capacity);

// Whether this program may capture the screen
b32 ScreenCaptureAllowed(b32 ask);

// A small picture of the display, always SDR (8-bit sRGB), even when the display is in HDR
// The OS converts it and kraft does no tone mapping, so on Windows anything brighter than SDR white clips
// Returns false when the display cannot be captured
b32 ScreenThumbnail(const ScreenOutput* output, u32 max_width, u32 max_height, u8* out_rgba, u32* out_width, u32* out_height);

// Starts capturing the display
// On Windows `device` has to be on the display's adapter; the Mac takes doesn't care
// A Mac captures at `width` by `height` when they are given, smaller than the display and of its shape, and
// ScreenCaptureKit scales; Windows captures at the display's own size, and VideoConvert scales
b32 ScreenCaptureOpen(ScreenCapture* capture, const ScreenOutput* output, MediaDevice* device, u32 width = 0, u32 height = 0);

// Waits up to `timeout_milliseconds` for the display to change
ScreenCaptureStatus ScreenCaptureAcquire(ScreenCapture* capture, u32 timeout_milliseconds, ScreenFrame* out_frame);
void ScreenCaptureRelease(ScreenCapture* capture);
void ScreenCaptureClose(ScreenCapture* capture);

} // namespace kraft
