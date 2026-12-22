#pragma once

#include <media/kraft_media_base.h>

// HEVC encoding on a Mac's media engine through VideoToolbox

namespace kraft {

struct VtencSettings {
    u32 width;
    u32 height;
    u32 frames_per_second;
    u32 bits_per_second;
};

struct VtencPacket {
    // One frame as Annex B, with the parameter sets before a keyframe, valid until the next VtencEncode
    const u8* data;
    u32 size;
    b32 keyframe;
};

struct Vtenc;

// Opens the hardware encoder for 8-bit HEVC marked BT.709, without B-frames and without keyframes of its own
// Uses the low-latency rate control when the Mac has it; otherwise favours speed and limits the bitrate over each second
// Returns null, with the reason logged, when this Mac has no hardware HEVC encoder for the settings' size
// A setting the encoder refuses is only warned about
Vtenc* VtencOpen(ArenaAllocator* arena, const VtencSettings* settings);

// Encodes `pixel_buffer`, a CVPixelBufferRef of the settings' size in BGRA or 4:2:0, and waits for the result
// With a null `pixel_buffer` the picture encoded last is encoded again, which makes a keyframe of a display that has
// not changed
// `force_keyframe` asks for a keyframe; VideoToolbox cannot be told to stop predicting from a lost frame, so that is
// how to recover from one
// Returns true with an empty `out_packet` when the rate control drops the frame
// Returns false, with the reason logged, when the frame cannot be encoded or is too large for the packet buffer
// Returns false without logging when no picture has been given yet
b32 VtencEncode(Vtenc* encoder, void* pixel_buffer, b32 force_keyframe, VtencPacket* out_packet);
void VtencClose(Vtenc* encoder);

} // namespace kraft
