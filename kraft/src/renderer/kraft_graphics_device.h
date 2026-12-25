#pragma once

#include <renderer/gpu/kraft_gpu.h>
#include <renderer/kraft_renderer_types.h>

namespace kraft {
struct Window;
}

namespace kraft::r {

// Vulkan only guarantees 128 bytes
#define KRAFT_GRAPHICS_MAX_CONSTANTS_SIZE 128
// Most rects BeginDrawing and EndFrame take
#define KRAFT_GRAPHICS_MAX_FRAME_AREAS 16

struct PixelRect
{
    i32 x;
    i32 y;
    i32 width;
    i32 height;
};

struct GraphicsDeviceDescription
{
    Window*       window;
    GpuPreference gpu_preference;
    // 0: vsync, 1: mailbox, 2: immediate
    // Direct3D 11 and Metal don't have mailbox, so 1 behaves like 2
    u32           present_mode;
    // Direct3D debug layer, Vulkan validation layer or Metal API validation, if installed
    bool          enable_validation;
    // Frames the CPU can work on ahead of the GPU: 1 has the lowest input latency, 2 a higher frame rate
    // Vulkan only; the others always have 1
    u32           frames_in_flight = 1;
    // Asks for a GPU with what the 3D renderer draws with: depth, bindless textures, push descriptors and buffer addresses
    // Vulkan only
    bool          features_3d;
    // Stops frames from stretching while the window is resized, if the driver can; costs a little on every frame
    // Vulkan only; Direct3D 11 and Metal always do this
    bool          present_one_to_one;
    // Needed to read frames back in EndFrame; makes the swapchain images copyable, which costs some driver optimizations
    bool          allow_capture;
    // Windows and Vulkan only: the chosen GPU's driver is saved in this file, so the next launch loads only that driver
    // Leave empty to load every driver
    String8       vulkan_driver_hint_path;
    // Initial size of the texture pool
    u32           texture_capacity;
};

struct GraphicsFrame
{
    u32  width;
    u32  height;
    // The swapchain images are new, so there's no earlier frame in them
    bool fresh;
};

struct DrawingDescription
{
    // Draws into the frame instead of `color`
    bool             into_frame = false;
    Handle<Texture>  color;
    // Cleared to 1 before drawing
    Handle<Texture>  depth;
    // For MSAA: drawn into first, then averaged into the frame or `color` by EndDrawing
    // Needs their size and format, and a clear_color, since it loses its contents each time
    Handle<Texture>  multisampled_color;
    // Null keeps what's already there
    const Vec4f*     clear_color = nullptr;
    // The parts to clear, or none for all of it
    // Only for the frame, with supports_partial_redraw; use SetScissor to limit the drawing itself
    const PixelRect* areas = nullptr;
    u32              area_count = 0;
    // Turns the picture upside down, for projections whose Y points up
    bool             flip_y = false;

#if !KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    // Made for the textures above; not needed for the frame
    Handle<RenderPass> render_pass;
#endif
};

struct GraphicsDevice
{
    RendererBackendType type;
    // True if a texture's channels can be remapped, such as reading red as alpha (TextureDescription::swizzle); otherwise the shader has to do it
    bool                swizzles_textures;
    // True if a frame can redraw only the parts that changed, over an earlier frame that's still in the image
    // Direct3D 11 sets it in Init, since it depends on the driver
    bool                supports_partial_redraw;
    // Filled in by Init; Vulkan only
    GPUDevice           gpu;

    // Starts the API on the window and sets ResourceManager to this API's
    // Returns false if the API or a GPU for it isn't available, so the caller can try another API
    bool (*Init)(const GraphicsDeviceDescription* description);
    // Shuts the API down and destroys everything the ResourceManager made
    void (*Shutdown)();

    // Blocks until the display is ready for another frame
    // Call before reading input, so the frame shows the latest
    // Null if BeginFrame does the waiting
    void (*WaitForFrame)();
    // Starts a frame at the window's current size
    // Returns false if there's nothing to draw into, such as when the window is minimized; skip the frame then
    bool (*BeginFrame)(GraphicsFrame* out_frame);
    // Ends the frame and shows it
    // capture: null, or where to read the frame back to; FrameCaptureFree is called on it if that fails
    // changed: areas that differ from the last frame, or none if all of it changed
    // Returns false if the frame couldn't be shown
    bool (*EndFrame)(FrameCapture* capture, const PixelRect* changed, u32 changed_count);

    // Ends the frame without showing it, so the last one stays on screen
    // Call instead of EndFrame when nothing changed; only for supports_partial_redraw
    void (*AbandonFrame)();
    // Reads back what's drawn so far
    // Call after EndDrawing; used to check that a partial redraw matches a full one
    // Only for supports_partial_redraw
    void (*ReadFrame)(FrameCapture* capture);

    // Sets a function that draws on top of every frame, for a second renderer on the same window; Vulkan only
    // EndFrame calls it before it shows the frame; do all the drawing in there, from BeginDrawing to EndDrawing
    // Null stops it; do that before destroying what it draws with
    // Returns false if nothing has started the API yet
    bool (*SetOverlay)(void (*draw)());
    // Gets the frame that BeginFrame started, for an overlay to fit its drawing to; Vulkan only
    // Returns false between frames
    bool (*CurrentFrame)(GraphicsFrame* out_frame);

    // Starts drawing into the frame or into textures, and clears them first
    // The viewport and scissor cover all of it; every texture has to be the same size
    // Call between BeginFrame and EndFrame, and call EndDrawing before drawing into something else
    // Direct3D 11 and Metal can only draw into the frame, without depth or MSAA
    void (*BeginDrawing)(const DrawingDescription& description);
    // Finishes the drawing; textures with TEXTURE_USAGE_FLAGS_SAMPLED can be used by later draws of the same frame
    // Other textures lose what was drawn into them
    void (*EndDrawing)();
    // Sets the pipeline the next draws use; call it before the other Set functions
    void (*SetPipeline)(Handle<Pipeline> pipeline);
    // Sets the push constants, up to KRAFT_GRAPHICS_MAX_CONSTANTS_SIZE bytes
    void (*SetConstants)(const void* data, u32 size);
    void (*SetVertexBuffer)(BufferView vertices);
    // Sets the indices DrawIndexed uses; they're 32-bit, and the offset has to be a multiple of 4
    // Stays set until EndDrawing, even when the pipeline changes
    void (*SetIndexBuffer)(BufferView indices);
    void (*SetBindGroup)(Handle<BindGroup> bind_group);
    // Sets what's in a set without making a bind group, for things that change every frame; Vulkan only
    // The pipeline's PipelineSet needs push_descriptors; `entries` has to have everything its shaders use
    // Stays set when the pipeline changes, as long as the new one has the same sets up to this one
    void (*SetBindings)(u32 set_index, const BindGroupEntry* entries, u32 entry_count);
    // Limits drawing to a rect, which has to be inside the frame or texture and not empty
    void (*SetScissor)(PixelRect scissor);
    void (*Draw)(u32 vertex_count, u32 first_vertex);
    void (*DrawIndexed)(u32 index_count, u32 first_index);

    // Returns the format of the frame's image, for PipelineDescription::color_format
    Format::Enum (*FrameFormat)();
    bool (*IsVsynced)();
    // Returns the GPU's name and type, such as "NVIDIA GeForce RTX 5060 (discrete)"
    const char* (*GpuName)();
    // Returns "d3d11", "d3d11 warp", "vulkan" or "metal"
    const char* (*ApiName)();
    // Returns the name to show people: "Direct3D 11", "Vulkan" or "Metal"
    const char* (*ApiTitle)();
};

extern GraphicsDevice g_vulkan_graphics_device;
extern GraphicsDevice g_d3d11_graphics_device;
extern GraphicsDevice g_metal_graphics_device;

} // namespace kraft::r
