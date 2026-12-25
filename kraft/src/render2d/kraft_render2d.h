#pragma once

#include <core/kraft_core.h>
#include <core/kraft_math.h>
#include <renderer/gpu/kraft_gpu.h>
#include <renderer/kraft_renderer_types.h>

namespace kraft {
struct Window;
}

namespace kraft::r2d {

struct RendererConfig
{
    // Tried first; on Windows the other API is the fallback
    // Macs always use Metal
    RendererBackendType backend = RENDERER_BACKEND_TYPE_D3D11;
    // Direct3D debug layer, Vulkan validation layer or Metal API validation, if installed
    bool                enable_validation = false;
    // 0: vsync, 1: mailbox, 2: immediate
    // Direct3D 11 and Metal don't have mailbox, so 1 behaves like 2
    u32                 present_mode = 0;
    GpuPreference       gpu_preference = GPU_PREFERENCE_DISPLAY;
    // Needed for RendererCaptureNextFrame; makes the swapchain images copyable, which costs some driver optimizations
    bool                allow_capture = false;
    // Redraws every partial repaint as a full frame and logs an error if the two don't match
    // Direct3D 11 only, since it's the only API with partial repaints
    bool                check_repaints = false;
    // Windows only: the chosen GPU's Vulkan driver is saved in this file, so the next launch loads only that driver
    // Leave empty to load every driver
    String8             vulkan_driver_hint_path = {};
    // Draws on top of the 3D renderer's frames, using its device and swapchain
    // Call RendererBeginFrame and RendererEndFrame between the 3D renderer's PrepareFrame and EndMainRenderpass
    // Call RendererShutdown before the 3D renderer shuts down
    // Windows and Vulkan only; backend, gpu_preference, present_mode, allow_capture and vulkan_driver_hint_path are ignored
    bool                overlay = false;
};

// Starts the renderer on the window
// Returns false if none of the APIs could start; the reason is logged
bool RendererInit(Window* window, const RendererConfig* config);
void RendererShutdown();

// Returns true once after a frame ran out of vertex memory and dropped quads; the next frame has more, so draw again
b32 RendererTakeDroppedGeometry();
// Returns true if showing a frame waits for the display; otherwise the app has to pace its loop itself
b32 RendererIsVsynced();
const char* RendererGpuName();
// Returns "d3d11", "d3d11 warp", "vulkan" or "metal"
const char* RendererApiName();
// Returns the name to show people: "Direct3D 11", "Vulkan" or "Metal"
const char* RendererApiTitle();

// Blocks until the display is ready for another frame; read input after this to keep latency low
void RendererWaitForFrame();
bool RendererBeginFrame(Vec4f clear_color);
// Draws the frame and shows it; returns false if nothing changed and the last frame was left on screen
b32 RendererEndFrame();

// Asks for the pixels of the next frame; needs RendererConfig::allow_capture
void RendererCaptureNextFrame();
// Forces the next frame to redraw everything, not only what changed
void RendererRepaintAll();
// Returns the frame asked for with RendererCaptureNextFrame once it's drawn; see FrameCaptureTake
// Pixels are RGBA, top row first, and valid until the next RendererCaptureNextFrame or RendererShutdown
FrameCaptureStatus RendererTakeCapture(u8** out_pixels, u32* out_width, u32* out_height);

// Creates a texture and fills it with `pixels`
// `pixels` has to hold width * height * 4 bytes, or width * height for R8_UNORM, row by row from the top with no gaps
// `size` is how many bytes `pixels` holds
// Use R8_UNORM for coverage, like glyphs and icons; it's drawn as white with the red channel as alpha
// Textures made directly with the ResourceManager work too if they have TEXTURE_USAGE_FLAGS_SAMPLED, but call RendererRepaintAll after changing or destroying one
// Returns an invalid handle if `size` is too small or the texture can't be made
r::Handle<Texture> RendererCreateTexture(u32 width, u32 height, const void* pixels, u64 size, r::Format::Enum format = r::Format::RGBA8_UNORM);
// Replaces all of a texture's pixels
// `pixels` has to hold as many bytes as RendererCreateTexture needed
// Returns false and leaves the texture as it was if `size` is less than that
bool RendererUpdateTexture(r::Handle<Texture> texture, const void* pixels, u64 size);
// Destroys a texture; quads that still use it draw nothing
// RendererShutdown destroys any textures that are left
void RendererDestroyTexture(r::Handle<Texture> texture);
// Returns a 1x1 white texture, for drawing plain colored quads
r::Handle<Texture> RendererWhiteTexture();

struct RTransform
{
    f32   scale;
    Vec2f offset;
};

void RendererPushRect(Rect dst, Vec4f color);
void RendererPushRectTextured(Rect dst, Rect uv, Vec4f color, r::Handle<Texture> tex);
// Draws a textured rect, rotated around its center
void RendererPushRectTexturedRotated(Rect dst, Rect uv, Vec4f color, r::Handle<Texture> tex, f32 radians);
// Draws a rect with rounded corners and a border
// radius: top-left, top-right, bottom-right, bottom-left; border: left, top, right, bottom
void RendererPushRectRounded(Rect dst, Vec4f fill, Vec4f border_color, Vec4f radius, Vec4f border, f32 softness);
// Draws a rounded rect with a dashed border
// Dashes are spaced evenly along each side, with one centered on each corner
void RendererPushRectDashed(Rect dst, Vec4f fill, Vec4f border_color, Vec4f radius, Vec4f border, f32 softness, f32 dash, f32 gap);
// Draws a shadow that fades out over `blur` pixels on both sides of the edge
void RendererPushShadow(Rect shape, Vec4f color, Vec4f radius, f32 blur);
void RendererPushClip(Rect clip);
void RendererPopClip();

// Scales everything drawn until the matching pop, clips included; nested transforms multiply
void RendererPushTransform(f32 scale, Vec2f pivot);
void RendererPopTransform();

} // namespace kraft::r2d
