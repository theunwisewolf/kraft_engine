#include <media/kraft_video_decode.h>
#include <media/kraft_hevc.h>

#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <VideoToolbox/VideoToolbox.h>

// HEVC decoding on the Mac through VideoToolbox, on the media engine
// VideoToolbox keeps the pictures a frame is predicted from by itself, but decodes a frame whose reference never came
// into a wrong picture without complaint
// So the stream's headers are read here to track which pictures are kept, and such a frame is refused before
// VideoToolbox sees it; with concealing on, it is handed over anyway and VideoToolbox fills in what is missing

namespace kraft {

#define KRAFT_DECODER_MAX_UNITS 128
// The most pictures a stream may keep to be predicted from
#define KRAFT_DECODER_MAX_KEPT 17
#define KRAFT_DECODER_PARAMETER_SET_BYTES 512

// A parameter set as the stream last brought it, kept to notice when a keyframe brings a different one
// The stream is assumed to have one of each kind (VPS, SPS, PPS), as an encoder writes it
struct DecoderParameterSet {
    u8 bytes[KRAFT_DECODER_PARAMETER_SET_BYTES];
    u32 size;
};

struct VideoDecoder {
    HevcParser* parser;
    VTDecompressionSessionRef session;
    CMVideoFormatDescriptionRef format;
    DecoderParameterSet vps;
    DecoderParameterSet sps;
    DecoderParameterSet pps;
    b32 ten_bit;

    // The latest picture decoded, held until a later one is
    CVPixelBufferRef picture;

    // What VideoToolbox hands back for the frame being decoded
    CVPixelBufferRef decoded;
    OSStatus decode_status;

    // The picture order counts of the pictures a later one may still be predicted from
    i32 kept[KRAFT_DECODER_MAX_KEPT];
    u32 kept_count;

    // The order count of the last picture that moved the count's high bits along, to work out the next one from
    i32 previous_order_count_lsb;
    i32 previous_order_count_msb;

    // Something has been decoded since the decoder opened or last started over
    b32 decoded_any;
    b32 conceal;
    b32 missed_reference;
};

VideoDecoder* VideoDecoderOpen(ArenaAllocator* arena, MediaDevice* device, MediaContext* context) {
    VideoDecoder* decoder = ArenaPush(arena, VideoDecoder);
    decoder->parser = ArenaPush(arena, HevcParser);
    return decoder;
}

// Stores `unit` in `set` as the stream's latest parameter set of its kind, setting `changed` when it differs
// Returns false, with the reason logged, when it is larger than `set` holds
static b32 DecoderRemember(DecoderParameterSet* set, const HevcUnit* unit, b32* changed) {
    if (unit->size > KRAFT_DECODER_PARAMETER_SET_BYTES) {
        KERROR("[decode] a parameter set of %u bytes, more than the %d kept", unit->size, KRAFT_DECODER_PARAMETER_SET_BYTES);
        return false;
    }

    if (set->size != unit->size || MemCmp(set->bytes, unit->data, unit->size) != 0) {
        MemCpy(set->bytes, unit->data, unit->size);
        set->size = unit->size;
        *changed = true;
    }

    return true;
}

static void DecoderCloseSession(VideoDecoder* decoder) {
    if (decoder->session) {
        VTDecompressionSessionInvalidate(decoder->session);
        CFRelease(decoder->session);
        decoder->session = nullptr;
    }
}

// Closes the session and forgets the kept pictures, so decoding starts again at the next keyframe
static void DecoderForget(VideoDecoder* decoder) {
    DecoderCloseSession(decoder);
    decoder->kept_count = 0;
    decoder->decoded_any = false;
}

// Makes a VideoToolbox session for `decoder->format` that has to decode on the media engine
// Returns false, with the reason logged, when this Mac cannot decode the stream there
static b32 DecoderOpenSession(VideoDecoder* decoder) {
    DecoderCloseSession(decoder);

    CFMutableDictionaryRef specification =
        CFDictionaryCreateMutable(kCFAllocatorDefault, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(specification, kVTVideoDecoderSpecification_RequireHardwareAcceleratedVideoDecoder, kCFBooleanTrue);

    // Pictures Metal can read as textures without a copy
    SInt32 pixel_format = decoder->ten_bit ? kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    CFNumberRef pixel_format_number = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &pixel_format);
    CFDictionaryRef no_properties = CFDictionaryCreate(kCFAllocatorDefault, nullptr, nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFMutableDictionaryRef attributes = CFDictionaryCreateMutable(kCFAllocatorDefault, 3, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(attributes, kCVPixelBufferPixelFormatTypeKey, pixel_format_number);
    CFDictionarySetValue(attributes, kCVPixelBufferMetalCompatibilityKey, kCFBooleanTrue);
    CFDictionarySetValue(attributes, kCVPixelBufferIOSurfacePropertiesKey, no_properties);

    OSStatus status = VTDecompressionSessionCreate(kCFAllocatorDefault, decoder->format, specification, attributes, nullptr, &decoder->session);
    CFRelease(attributes);
    CFRelease(no_properties);
    CFRelease(pixel_format_number);
    CFRelease(specification);
    if (status != noErr) {
        KERROR("[decode] this Mac does not decode HEVC %s on its media engine: %d", decoder->ten_bit ? "Main10" : "Main", (int)status);
        decoder->session = nullptr;
        return false;
    }
    VTSessionSetProperty(decoder->session, kVTDecompressionPropertyKey_RealTime, kCFBooleanTrue);

    CMVideoDimensions dimensions = CMVideoFormatDescriptionGetDimensions(decoder->format);
    KINFO("[decode] HEVC %s through VideoToolbox, %dx%d", decoder->ten_bit ? "Main10" : "Main", dimensions.width, dimensions.height);
    return true;
}

static b32 DecoderHolds(const i32* order_counts, u32 count, i32 wanted) {
    for (u32 index = 0; index < count; index++) {
        if (order_counts[index] == wanted) {
            return true;
        }
    }

    return false;
}

b32 VideoDecoderMissedReference(const VideoDecoder* decoder) {
    return decoder->missed_reference;
}

void VideoDecoderSetConceal(VideoDecoder* decoder, b32 conceal) {
    decoder->conceal = conceal;
}

b32 VideoDecoderDecode(VideoDecoder* decoder, const u8* data, u32 size, VideoPicture* out_picture) {
    MemZero(out_picture, sizeof(*out_picture));
    decoder->missed_reference = false;

    HevcUnit units[KRAFT_DECODER_MAX_UNITS];
    u32 unit_count = HevcSplitUnits(data, size, units, KRAFT_DECODER_MAX_UNITS);
    HevcSliceHeader header = {};
    const HevcUnit* first_slice = nullptr;
    b32 parameters_changed = false;
    // The bytes VideoToolbox is handed: every unit but the parameter sets and access unit delimiters, each after its length
    u32 sample_bytes = 0;

    for (u32 index = 0; index < unit_count; index++) {
        const HevcUnit* unit = &units[index];
        if (unit->type == HEVC_UNIT_VPS) {
            if (!DecoderRemember(&decoder->vps, unit, &parameters_changed)) {
                return false;
            }
        } else if (unit->type == HEVC_UNIT_SPS) {
            if (!HevcParseSps(decoder->parser, unit) || !DecoderRemember(&decoder->sps, unit, &parameters_changed)) {
                return false;
            }
        } else if (unit->type == HEVC_UNIT_PPS) {
            if (!HevcParsePps(decoder->parser, unit) || !DecoderRemember(&decoder->pps, unit, &parameters_changed)) {
                return false;
            }
        } else if (HevcIsSlice(unit->type)) {
            HevcSliceHeader slice_header;
            if (!HevcParseSliceHeader(decoder->parser, unit, &slice_header)) {
                return false;
            }

            if (slice_header.first_slice_segment_in_pic_flag) {
                if (first_slice) {
                    KERROR("[decode] a packet holds more than one picture");
                    return false;
                }

                header = slice_header;
                first_slice = unit;
            }
        }
    
        if (unit->type < HEVC_UNIT_VPS || unit->type > HEVC_UNIT_PPS + 1) {
            sample_bytes += 4 + unit->size;
        }
    }

    if (!first_slice) {
        KERROR("[decode] a packet with no picture in it");
        return false;
    }

    const HevcPps* pps = &decoder->parser->pps[header.pps_id];
    const HevcSps* sps = &decoder->parser->sps[pps->sps_id];
    if (sps->bit_depth_luma_minus8 != 0 && sps->bit_depth_luma_minus8 != 2) {
        KERROR("[decode] the stream is %u bits a sample; kraft decodes 8 and 10", sps->bit_depth_luma_minus8 + 8);
        return false;
    }
    b32 ten_bit = sps->bit_depth_luma_minus8 == 2;

    b32 keyframe = HevcIsKeyframe(first_slice->type);
    b32 instant_refresh = first_slice->type == HEVC_UNIT_IDR_W_RADL || first_slice->type == HEVC_UNIT_IDR_N_LP;
    b32 starts_sequence = instant_refresh || (keyframe && (!decoder->decoded_any || first_slice->type < HEVC_UNIT_IDR_W_RADL));
    if (!keyframe && !decoder->decoded_any) {
        KERROR("[decode] The stream has to start on a keyframe");
        return false;
    }

    // The picture order count (HEVC clause 8.3.1); the slice carries only its low bits
    i32 order_count_range = 1 << (sps->log2_max_pic_order_cnt_lsb_minus4 + 4);
    i32 order_count_lsb = (i32)header.slice_pic_order_cnt_lsb;
    i32 order_count_msb = 0;
    if (!starts_sequence) {
        i32 previous_lsb = decoder->previous_order_count_lsb;
        order_count_msb = decoder->previous_order_count_msb;
        if (order_count_lsb < previous_lsb && previous_lsb - order_count_lsb >= order_count_range / 2) {
            order_count_msb += order_count_range;
        } else if (order_count_lsb > previous_lsb && order_count_lsb - previous_lsb > order_count_range / 2) {
            order_count_msb -= order_count_range;
        }
    }
    i32 order_count = order_count_msb + order_count_lsb;

    // The pictures this one is predicted from, and those kept only for later pictures (HEVC clause 8.3.2)
    i32 used[2 * KRAFT_HEVC_MAX_REFERENCES];
    i32 kept_for_later[2 * KRAFT_HEVC_MAX_REFERENCES];
    u32 used_count = 0;
    u32 kept_for_later_count = 0;
    if (!instant_refresh) {
        const HevcShortTermSet* set = &header.short_term_set;
        for (u32 index = 0; index < set->negative_count; index++) {
            i32 referenced = order_count + set->negative_delta[index];
            if (set->negative_used[index]) {
                used[used_count++] = referenced;
            } else {
                kept_for_later[kept_for_later_count++] = referenced;
            }
        }

        for (u32 index = 0; index < set->positive_count; index++) {
            i32 referenced = order_count + set->positive_delta[index];
            if (set->positive_used[index]) {
                used[used_count++] = referenced;
            } else {
                kept_for_later[kept_for_later_count++] = referenced;
            }
        }
    }

    // A kept picture the set leaves out is never used again, so it is dropped
    // A picture the set uses that is not kept is a missed reference
    u32 still_kept = 0;
    for (u32 index = 0; index < decoder->kept_count; index++) {
        i32 order = decoder->kept[index];
        if (DecoderHolds(used, used_count, order) || DecoderHolds(kept_for_later, kept_for_later_count, order)) {
            decoder->kept[still_kept++] = order;
        }
    }

    decoder->kept_count = still_kept;
    for (u32 index = 0; index < used_count; index++) {
        if (!DecoderHolds(decoder->kept, decoder->kept_count, used[index])) {
            decoder->missed_reference = true;
        }
    }

    if (decoder->missed_reference && !decoder->conceal) {
        return false;
    }

    // New parameter sets, as when the picture changes size, get a new format, and a new session when the current one
    // cannot take it
    if (parameters_changed || !decoder->format) {
        if (!decoder->vps.size || !decoder->sps.size || !decoder->pps.size) {
            KERROR("[decode] the stream has not brought all three of its parameter sets");
            return false;
        }

        const u8* sets[3] = {decoder->vps.bytes, decoder->sps.bytes, decoder->pps.bytes};
        size_t set_sizes[3] = {decoder->vps.size, decoder->sps.size, decoder->pps.size};
        CMVideoFormatDescriptionRef format = nullptr;
        OSStatus made = CMVideoFormatDescriptionCreateFromHEVCParameterSets(kCFAllocatorDefault, 3, sets, set_sizes, 4, nullptr, &format);
        if (made != noErr) {
            KERROR("[decode] VideoToolbox does not take the stream's parameter sets: %d", (int)made);
            return false;
        }

        if (decoder->format) {
            CFRelease(decoder->format);
        }

        decoder->format = format;
        if (decoder->session && (decoder->ten_bit != ten_bit || !VTDecompressionSessionCanAcceptFormatDescription(decoder->session, format))) {
            DecoderCloseSession(decoder);
        }
    }

    if (!decoder->session) {
        decoder->ten_bit = ten_bit;
        if (!DecoderOpenSession(decoder)) {
            return false;
        }
    }

    // The frame as VideoToolbox reads it: each unit after its length in four big-endian bytes
    CMBlockBufferRef block = nullptr;
    OSStatus status = CMBlockBufferCreateWithMemoryBlock(kCFAllocatorDefault, nullptr, sample_bytes, kCFAllocatorDefault, nullptr, 0, sample_bytes,
                                                         kCMBlockBufferAssureMemoryNowFlag, &block);
    char* sample_data = nullptr;
    if (status == noErr) {
        status = CMBlockBufferGetDataPointer(block, 0, nullptr, nullptr, &sample_data);
    }

    if (status != noErr) {
        KERROR("[decode] no memory to hand VideoToolbox a frame of %u bytes: %d", sample_bytes, (int)status);
        if (block) {
            CFRelease(block);
        }

        return false;
    }

    u32 written = 0;
    for (u32 index = 0; index < unit_count; index++) {
        const HevcUnit* unit = &units[index];
        if (unit->type >= HEVC_UNIT_VPS && unit->type <= HEVC_UNIT_PPS + 1) {
            continue;
        }

        sample_data[written + 0] = (char)(unit->size >> 24);
        sample_data[written + 1] = (char)(unit->size >> 16);
        sample_data[written + 2] = (char)(unit->size >> 8);
        sample_data[written + 3] = (char)unit->size;
        MemCpy(sample_data + written + 4, unit->data, unit->size);
        written += 4 + unit->size;
    }

    CMSampleBufferRef sample = nullptr;
    size_t sample_size = sample_bytes;
    status = CMSampleBufferCreateReady(kCFAllocatorDefault, block, decoder->format, 1, 0, nullptr, 1, &sample_size, &sample);
    CFRelease(block);
    if (status != noErr) {
        KERROR("[decode] Frame could not be wrapped for VideoToolbox: %d", (int)status);
        return false;
    }

    // Without the flag for decoding in the background, VideoToolbox decodes the frame before it returns
    VideoDecoder* target = decoder;
    decoder->decoded = nullptr;
    decoder->decode_status = noErr;
    VTDecodeInfoFlags info = 0;
    status = VTDecompressionSessionDecodeFrameWithOutputHandler(
        decoder->session, sample, 0, &info, ^(OSStatus frame_status, VTDecodeInfoFlags frame_info, CVImageBufferRef image, CMTime, CMTime) {
            target->decode_status = frame_status;
            if (frame_status == noErr && image && !(frame_info & kVTDecodeInfo_FrameDropped) && !target->decoded) {
                target->decoded = CVPixelBufferRetain(image);
            }
        });

    if (status == noErr) {
        VTDecompressionSessionWaitForAsynchronousFrames(decoder->session);
    }

    CFRelease(sample);

    if (status == kVTInvalidSessionErr || decoder->decode_status == kVTInvalidSessionErr) {
        // The session has ended, as happens when the Mac sleeps; a new one starts at the next keyframe
        KWARN("[decode] VideoToolbox's session ended; decoding starts again at the next keyframe");
        if (decoder->decoded) {
            CVPixelBufferRelease(decoder->decoded);
            decoder->decoded = nullptr;
        }

        DecoderForget(decoder);
        return false;
    }

    if (status != noErr || decoder->decode_status != noErr || !decoder->decoded) {
        KERROR("[decode] VideoToolbox could not decode the frame: %d, %d", (int)status, (int)decoder->decode_status);
        if (decoder->decoded) {
            CVPixelBufferRelease(decoder->decoded);
            decoder->decoded = nullptr;
        }

        return false;
    }

    if (decoder->picture) {
        CVPixelBufferRelease(decoder->picture);
    }

    decoder->picture = decoder->decoded;
    decoder->decoded = nullptr;

    // Kept, as later pictures may be predicted from it; when the list is full, the earliest kept picture makes room
    if (decoder->kept_count == KRAFT_DECODER_MAX_KEPT) {
        u32 earliest = 0;
        for (u32 index = 1; index < decoder->kept_count; index++) {
            if (decoder->kept[index] < decoder->kept[earliest]) {
                earliest = index;
            }
        }

        decoder->kept[earliest] = decoder->kept[--decoder->kept_count];
    }

    decoder->kept[decoder->kept_count++] = order_count;
    decoder->decoded_any = true;

    // Only a picture that others in its layer may be predicted from moves the count's high bits along
    b32 leading_picture = first_slice->type >= 6 && first_slice->type <= 9;
    b32 nothing_predicted_from_it = first_slice->type <= 14 && (first_slice->type & 1) == 0;
    if (first_slice->temporal_id == 0 && !leading_picture && !nothing_predicted_from_it) {
        decoder->previous_order_count_lsb = order_count_lsb;
        decoder->previous_order_count_msb = order_count_msb;
    }

    // VideoToolbox hands over the picture already cropped; should a buffer come as large as the coded picture, the crop
    // is applied here instead
    u32 buffer_width = (u32)CVPixelBufferGetWidth(decoder->picture);
    u32 buffer_height = (u32)CVPixelBufferGetHeight(decoder->picture);
    u32 cropped_width = sps->pic_width_in_luma_samples - sps->crop_left - sps->crop_right;
    u32 cropped_height = sps->pic_height_in_luma_samples - sps->crop_top - sps->crop_bottom;
    b32 uncropped = buffer_width >= sps->pic_width_in_luma_samples && buffer_height >= sps->pic_height_in_luma_samples &&
                    (cropped_width != sps->pic_width_in_luma_samples || cropped_height != sps->pic_height_in_luma_samples);
    out_picture->pixel_buffer = decoder->picture;
    out_picture->crop_left = uncropped ? sps->crop_left : 0;
    out_picture->crop_top = uncropped ? sps->crop_top : 0;
    out_picture->width = cropped_width < buffer_width ? cropped_width : buffer_width;
    out_picture->height = cropped_height < buffer_height ? cropped_height : buffer_height;
    out_picture->ten_bit = ten_bit;
    out_picture->keyframe = keyframe;
    out_picture->picture_order_count = order_count;

    return true;
}

void VideoDecoderWaitForPicture(VideoDecoder* decoder, const VideoPicture* picture) {
    // VideoToolbox has finished the picture by the time VideoDecoderDecode returns it
}

u64 VideoDecoderReadPicture(VideoDecoder* decoder, const VideoPicture* picture, u8* out, u64 capacity) {
    u32 bytes_per_sample = picture->ten_bit ? 2 : 1;
    u32 chroma_width = picture->width / 2;
    u32 chroma_height = picture->height / 2;
    u64 luma_bytes = (u64)picture->width * picture->height * bytes_per_sample;
    u64 chroma_bytes = (u64)chroma_width * chroma_height * bytes_per_sample;
    u64 total_bytes = luma_bytes + 2 * chroma_bytes;
    if (capacity < total_bytes) {
        return 0;
    }

    CVPixelBufferRef buffer = (CVPixelBufferRef)picture->pixel_buffer;
    if (CVPixelBufferLockBaseAddress(buffer, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) {
        KERROR("[decode] A decoded picture cannot be read back");
        return 0;
    }

    // The buffer holds a plane of luma rows, then one of interleaved chroma pairs; x420 keeps its 10 bits at the top of 16
    const u8* luma_rows = (const u8*)CVPixelBufferGetBaseAddressOfPlane(buffer, 0);
    const u8* chroma_rows = (const u8*)CVPixelBufferGetBaseAddressOfPlane(buffer, 1);
    u64 luma_pitch = CVPixelBufferGetBytesPerRowOfPlane(buffer, 0);
    u64 chroma_pitch = CVPixelBufferGetBytesPerRowOfPlane(buffer, 1);
    u8* luma_out = out;
    u8* first_chroma_out = out + luma_bytes;
    u8* second_chroma_out = first_chroma_out + chroma_bytes;
    for (u32 y = 0; y < picture->height; y++) {
        const u8* row = luma_rows + (u64)(y + picture->crop_top) * luma_pitch + (u64)picture->crop_left * bytes_per_sample;
        if (!picture->ten_bit) {
            MemCpy(luma_out, row, picture->width);
            luma_out += picture->width;
            continue;
        }

        for (u32 x = 0; x < picture->width; x++) {
            u16 sample;
            MemCpy(&sample, row + (u64)x * 2, 2);
            sample >>= 6;
            MemCpy(luma_out, &sample, 2);
            luma_out += 2;
        }
    }

    for (u32 y = 0; y < chroma_height; y++) {
        const u8* row = chroma_rows + (u64)(y + picture->crop_top / 2) * chroma_pitch + (u64)(picture->crop_left / 2) * 2 * bytes_per_sample;
        for (u32 x = 0; x < chroma_width; x++) {
            if (!picture->ten_bit) {
                *first_chroma_out++ = row[(u64)x * 2];
                *second_chroma_out++ = row[(u64)x * 2 + 1];
                continue;
            }

            u16 pair[2];
            MemCpy(pair, row + (u64)x * 4, 4);
            pair[0] >>= 6;
            pair[1] >>= 6;
            MemCpy(first_chroma_out, &pair[0], 2);
            MemCpy(second_chroma_out, &pair[1], 2);
            first_chroma_out += 2;
            second_chroma_out += 2;
        }
    }

    CVPixelBufferUnlockBaseAddress(buffer, kCVPixelBufferLock_ReadOnly);
    return total_bytes;
}

void VideoDecoderClose(VideoDecoder* decoder) {
    if (!decoder) {
        return;
    }

    DecoderCloseSession(decoder);
    if (decoder->format) {
        CFRelease(decoder->format);
        decoder->format = nullptr;
    }

    if (decoder->picture) {
        CVPixelBufferRelease(decoder->picture);
        decoder->picture = nullptr;
    }
}

} // namespace kraft
