#pragma once

#include <media/kraft_media_base.h>
#include <media/kraft_screen_capture.h>

struct ID3D11Buffer;
struct ID3D11VertexShader;
struct ID3D11PixelShader;
struct ID3D11RasterizerState;
struct ID3D11RenderTargetView;
struct ID3D11SamplerState;
struct ID3D11ShaderResourceView;

namespace kraft {

#if defined(KRAFT_PLATFORM_WINDOWS)

// Prepares captures for the encoder: owns `target`, the texture the encoder reads, at the encoder's size
// HDR captures are converted to PQ; SDR ones are copied as they are, or scaled when `target` is smaller
struct VideoConvert {
    ID3D11Device* device;
    ID3D11DeviceContext* context;
    ID3D11VertexShader* vertex_shader;

    // The shader that draws the capture into `target`; null when a plain copy does instead (SDR at the same size)
    // HDR: converts to PQ; smaller target: scales; HDR and smaller: one shader that does both
    // Scaling averages the capture's pixels that each target pixel covers
    ID3D11PixelShader* pixel_shader;
    ID3D11RasterizerState* rasterizer;
    ID3D11SamplerState* sampler;
    ID3D11Buffer* scale_constants;

    // The texture the encoder reads, at the encoder's size
    // HDR: 10-bit RGB (R10G10B10A2) in BT.2020 with the PQ curve; SDR: BGRA8, the capture's format
    ID3D11Texture2D* target;
    ID3D11RenderTargetView* target_view;

    // A copy the shader can read, for captures made without D3D11_BIND_SHADER_RESOURCE
    ID3D11Texture2D* source_copy;
    ID3D11ShaderResourceView* source_copy_view;

    // The target's size, which the encoder is created with
    u32 width;
    u32 height;

    // The capture's size
    u32 source_width;
    u32 source_height;

    // The capture is HDR (16-bit float)
    b32 hdr;

    // The target is smaller than the capture
    b32 scaled;

    // Whether the first run has logged if the capture is read in place or copied first
    b32 reported_path;
};

// Sets `convert` up for one capture stream, before the first VideoConvertRun: makes `target` and the shader pass that fills it
// `width`, `height` and `source_format` describe the capture; `target_width` and `target_height` are the size to encode at
// A target dimension that is 0 or larger than the capture's keeps the capture's
// Returns false, with the reason logged and nothing left to destroy, when the GPU objects cannot be made
b32 VideoConvertCreate(VideoConvert* convert, ID3D11Device* device, ID3D11DeviceContext* context, u32 width, u32 height, ScreenPixelFormat source_format, u32 target_width = 0, u32 target_height = 0);

// Fills `target` from one captured frame: a plain copy for SDR at the same size, the shader pass otherwise
// `source` has the capture's size and the format given to VideoConvertCreate
// A `source` the shader cannot read is copied into `source_copy` first, which is made the first time it is needed
// Only queues the GPU work; release `source` once the GPU has run it
// Returns false, with the reason logged, when a view of `source` or the copy cannot be made
b32 VideoConvertRun(VideoConvert* convert, ID3D11Texture2D* source);
void VideoConvertDestroy(VideoConvert* convert);

// A moving test picture in 16-bit float, the format an HDR display is captured in
// A frame number gives the same picture on every machine, so runs and decoders can be compared frame by frame
struct VideoTestMotion {
    ID3D11DeviceContext* context;
    ID3D11VertexShader* vertex_shader;
    ID3D11PixelShader* motion_shader;
    ID3D11RasterizerState* rasterizer;
    ID3D11Buffer* constants;
    ID3D11Texture2D* texture;
    ID3D11RenderTargetView* texture_view;
    u32 width;
    u32 height;
};

b32 VideoTestMotionCreate(VideoTestMotion* generator, ID3D11Device* device, ID3D11DeviceContext* context, u32 width, u32 height);
// Draws frame `frame_index` of the test picture into `texture`
// Only queues the GPU work; `texture` holds the frame once the GPU has run it
void VideoTestMotionRender(VideoTestMotion* generator, u32 frame_index);
void VideoTestMotionDestroy(VideoTestMotion* generator);

#define KRAFT_VIDEO_TEST_PATTERN_BARS 8

// The bars' colours, left to right
extern const f32 g_video_test_pattern_bars_scrgb[KRAFT_VIDEO_TEST_PATTERN_BARS][3];

// Makes a 16-bit float texture of vertical bars in the colours of g_video_test_pattern_bars_scrgb
// The colours are known, so a decoder's output can be checked against them
// `scratch` holds the pixels only while the texture is made; the caller owns the texture and releases it
// Returns null, with the reason logged, when the texture cannot be made
ID3D11Texture2D* VideoTestPatternCreate(ArenaAllocator* scratch, ID3D11Device* device, u32 width, u32 height);

#else

// A moving test picture in SDR: colour bands, a square of noise and a moving white square
// Drawn on the CPU into BGRA pixel buffers VideoToolbox can encode; a frame number always gives the same picture
struct VideoTestMotion {
    // CVPixelBufferPoolRef
    void* pool;

    // CVPixelBufferRef drawn last, held until the next VideoTestMotionRender
    void* pixel_buffer;

    // The bands' colours along one period of the wave, three bytes each
    u8* wave;
    u32 wave_length;
    u32 width;
    u32 height;
};

b32 VideoTestMotionCreate(VideoTestMotion* generator, ArenaAllocator* arena, u32 width, u32 height);
// Draws frame `frame_index` of the test picture on the CPU into a new `pixel_buffer` from `pool`
// Releases the previous `pixel_buffer` first; it is left null when the pool has no buffer to give
void VideoTestMotionRender(VideoTestMotion* generator, u32 frame_index);
void VideoTestMotionDestroy(VideoTestMotion* generator);

#endif

} // namespace kraft
