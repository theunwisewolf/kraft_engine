#pragma once

#include <media/kraft_media_base.h>

struct ID3D11Texture2D;

namespace kraft {

// A decoded picture, valid until the next VideoDecoderDecode
struct VideoPicture {
#if defined(KRAFT_PLATFORM_WINDOWS)
    // An array texture of NV12 (8-bit) or P010 (10-bit) surfaces; the picture is element `slice`
    ID3D11Texture2D* surfaces;
    u32 slice;
#else
    // CVPixelBufferRef: two planes of 4:2:0 in video range, 420v when 8-bit, x420 when 10-bit (10 bits at the top of 16)
    void* pixel_buffer;
#endif

    // The part of the surface that holds the picture
    u32 crop_left;
    u32 crop_top;
    u32 width;
    u32 height;

    b32 ten_bit;
    b32 keyframe;
    i32 picture_order_count;
};

struct VideoDecoder;

// Opens an HEVC decoder that runs on the GPU, for 8- and 10-bit streams
// Windows uses Direct3D 11 video decoding; the Mac uses VideoToolbox
// The decoder proper is made at the first keyframe, and made again when the stream's size or bit depth changes
// `device` and `context` are used on Windows only
// Returns null, with the reason logged, when the GPU's driver has no video decoding; the Mac does not fail here
VideoDecoder* VideoDecoderOpen(ArenaAllocator* arena, MediaDevice* device, MediaContext* context);

// Decodes one frame into `out_picture`; pictures come out in the order frames go in, which suits streams without B-frames
// `data` is all of one frame's units with their start codes, as an encoder hands a frame over
// The stream has to start at a keyframe
// Returns false, with the reason logged, when the frame cannot be decoded
// A frame predicted from a picture that was never decoded fails without logging, unless VideoDecoderSetConceal is on
b32 VideoDecoderDecode(VideoDecoder* decoder, const u8* data, u32 size, VideoPicture* out_picture);

// Whether the last VideoDecoderDecode met a frame predicted from a picture that was never decoded, as after a lost frame
// Set whether or not concealing is on
b32 VideoDecoderMissedReference(const VideoDecoder* decoder);

// Turns concealing on or off; it starts off
// With it on, a frame whose reference was never decoded is decoded anyway instead of failing
// Windows decodes it from the latest picture; the Mac lets VideoToolbox fill in what is missing
// The result is wrong, and so is every frame predicted from it: how a stream looks when nothing repairs a loss
void VideoDecoderSetConceal(VideoDecoder* decoder, b32 conceal);

// Blocks until the GPU has finished decoding `picture`, so that a time taken after it includes the decode
// Returns at once on the Mac, where VideoDecoderDecode has already waited
void VideoDecoderWaitForPicture(VideoDecoder* decoder, const VideoPicture* picture);

// Copies `picture` into `out` cropped and planar 4:2:0: the luma plane, then the Cb plane, then the Cr plane
// A sample is a byte for 8-bit pictures, or two bytes, little endian, from 0 to 1023 for 10-bit ones
// `capacity` must hold width * height * 3 / 2 samples, for even sizes
// Returns the bytes written; 0 when `capacity` is too small, or, with the reason logged, when the picture cannot be read
u64 VideoDecoderReadPicture(VideoDecoder* decoder, const VideoPicture* picture, u8* out, u64 capacity);

void VideoDecoderClose(VideoDecoder* decoder);

} // namespace kraft
