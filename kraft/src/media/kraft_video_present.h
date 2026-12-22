#pragma once

#include <media/kraft_media_base.h>
#include <media/kraft_video_decode.h>

struct ID3D11Buffer;
struct ID3D11PixelShader;
struct ID3D11RasterizerState;
struct ID3D11RenderTargetView;
struct ID3D11SamplerState;
struct ID3D11ShaderResourceView;
struct ID3D11VertexShader;
struct IDXGISwapChain1;

namespace kraft {

struct VideoPresenterOptions {
    // The window starts on a display in HDR; VideoPresenterSetDisplayHdr changes it later
    b32 display_hdr;

    // How an HDR picture is tone-mapped for an SDR window: `white_nits` becomes SDR white (HDR video puts it at 203)
    // Everything from three quarters of white up to `peak_nits` is bent to fit under white; brighter clips
    // On the Mac both also go to the system as an HDR layer's metadata
    f32 white_nits;
    f32 peak_nits;
};

// Shows decoded pictures in a window that belongs to someone else
// That window's thread pumps its messages, and destroys it only after VideoPresenterClose
#if defined(KRAFT_PLATFORM_WINDOWS)
struct VideoPresenter {
    Window* window;
    MediaDevice* device;
    MediaContext* context;
    VideoPresenterOptions options;

    IDXGISwapChain1* swap_chain;
    ID3D11Texture2D* back_buffer;
    ID3D11RenderTargetView* back_buffer_view;

    // The swap chain's size, kept to the window's
    u32 width;
    u32 height;

    // DXGI's flags that allow tearing, when the system offers it, so a frame shows at once rather than at the next refresh
    u32 swap_chain_flags;
    u32 present_flags;

    // The swap chain is 10-bit PQ BT.2020, for an HDR picture on an HDR display; otherwise it is 8-bit sRGB
    b32 hdr_swap_chain;

    // The decoder's surfaces cannot be read by a shader, so each picture is copied here first
    // Read through a view of each of its two planes
    ID3D11Texture2D* picture;
    ID3D11ShaderResourceView* luma_view;
    ID3D11ShaderResourceView* chroma_view;
    u32 picture_width;
    u32 picture_height;
    b32 picture_ten_bit;

    ID3D11VertexShader* vertex_shader;
    ID3D11PixelShader* pixel_shader;
    ID3D11SamplerState* sampler;
    ID3D11RasterizerState* rasterizer;
    ID3D11Buffer* constants;
};
#else
struct VideoPresenter {
    Window* window;
    MediaDevice* device;
    MediaContext* context;
    VideoPresenterOptions options;

    // Objective-C objects, each holding one reference, kept as plain pointers so that C++ can hold the struct

    // NSView: the window's content view, which the picture's own view is added to
    void* view;

    // CAMetalLayer the picture is drawn into
    void* layer;

    // CVMetalTextureCacheRef, through which a decoded picture is read as textures
    void* texture_cache;

    // id<MTLRenderPipelineState> that draws into the layer as PQ, in BGR10A2
    void* pipeline_pq;

    // The same for an sRGB layer, in BGRA8
    void* pipeline_sdr;

    // id<MTLSamplerState>
    void* sampler;

    // What the layer was last asked to be; the main thread applies it a little later
    u32 width;
    u32 height;
    b32 layer_set_up;
    b32 hdr_layer;

    // Whether the display under the window can show more than SDR white, checked at most once a second
    b32 display_edr;
    f64 display_asked_at;
};
#endif

// Gets ready to draw into `window`: makes the shaders, and on the Mac the Metal layer, which the main thread puts in
// the window a little later
// Windows makes the swap chain at the first VideoPresenterDraw
// Returns false, with the reason logged, when the GPU objects cannot be made; call VideoPresenterClose either way
b32 VideoPresenterOpen(VideoPresenter* presenter, Window* window, MediaDevice* device, MediaContext* context, const VideoPresenterOptions* options);

// Draws `picture` as large as fits the window, keeping its shape with black bars, and shows it
// `stream_hdr` says the picture is PQ BT.2020 rather than BT.709
// An HDR picture on an HDR display is shown as it is; on an SDR display it is tone-mapped as the options say
// An SDR picture always goes out as sRGB, which the system places on an HDR display by itself
// On the Mac, a display that can show more than SDR white counts as HDR even when `display_hdr` is off
// Draws nothing while the window has no size; the Mac also lets a frame go when the layer has no drawable ready
// With `dump_path`, what was drawn is also written there as raw rows of four bytes a pixel, 8-bit BGRA or, when the
// window is HDR, 10-bit RGB; the Mac also writes what the window server shows to `<dump_path>.window`
// Returns false, with the reason logged, when the picture has an odd size or crop, or the GPU fails
b32 VideoPresenterDraw(VideoPresenter* presenter, const VideoPicture* picture, b32 stream_hdr, const char* dump_path);

// For when the window's display goes into or out of HDR; the next VideoPresenterDraw follows it
void VideoPresenterSetDisplayHdr(VideoPresenter* presenter, b32 display_hdr);
void VideoPresenterClose(VideoPresenter* presenter);

} // namespace kraft
