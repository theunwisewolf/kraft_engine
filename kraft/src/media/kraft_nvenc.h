#pragma once

#include <media/kraft_media_base.h>

struct ID3D11Device;
struct ID3D11Texture2D;

namespace kraft {

struct NvencSettings {
    u32 width;
    u32 height;
    u32 frames_per_second;
    u32 bits_per_second;

    // 1 is the fastest and 7 the best looking
    u32 preset;

    // The input is 10-bit RGB holding PQ BT.2020, encoded as Main10 and marked so; otherwise 8-bit BGRA marked BT.709
    b32 hdr;

    // How many earlier frames the encoder keeps to predict from
    // It predicts from the latest; the others are what it falls back on when NvencInvalidateFrames takes the latest away
    // 0 leaves it to the encoder
    u32 reference_frames;
};

struct NvencPacket {
    // One frame as Annex B, valid until NvencReleasePacket
    const u8* data;
    u32 size;
    b32 keyframe;
    u32 average_qp;
};

struct Nvenc;

// Opens NVIDIA's hardware encoder on `device` for HEVC without B-frames, tuned for the lowest latency, reading
// every frame from `input`
// Returns nullptr when the machine has no such encoder or it refuses the settings
Nvenc* NvencOpen(ArenaAllocator* arena, ID3D11Device* device, ID3D11Texture2D* input, const NvencSettings* settings);

// Encodes what `input` holds now and waits for the result
b32 NvencEncode(Nvenc* encoder, b32 force_keyframe, NvencPacket* out_packet);
void NvencReleasePacket(Nvenc* encoder);

// Tells the encoder never to predict from the frames numbered `first_frame` to `last_frame` again, counting the frames
// given to NvencEncode from 0
// The next frame is then predicted from an older one it still keeps, or is a keyframe when it keeps none
// Returns false when the encoder cannot do this
b32 NvencInvalidateFrames(Nvenc* encoder, u64 first_frame, u64 last_frame);
void NvencClose(Nvenc* encoder);

} // namespace kraft
