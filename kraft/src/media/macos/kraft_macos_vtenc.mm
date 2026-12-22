#include <media/kraft_vtenc.h>

#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <VideoToolbox/VideoToolbox.h>

namespace kraft {

// The size of each buffer a frame passes through, so the largest frame VtencEncode hands over, parameter sets included
#define KRAFT_VTENC_PACKET_BYTES (4u * 1024u * 1024u)

struct Vtenc {
    VTCompressionSessionRef session;
    VtencSettings settings;

    // The session has the low-latency rate control; without it, a data rate limit stands in
    b32 low_latency;

    // What VideoToolbox's output handler hands back for the frame being encoded
    CMSampleBufferRef encoded;
    OSStatus encode_status;
    b32 dropped;

    // The picture encoded last, held to be encoded again as a keyframe
    CVPixelBufferRef last_input;

    // Frames encoded so far, which gives each frame its time
    u64 frame_count;

    // The frame as VideoToolbox writes it, each unit after its length
    u8* sample;

    // The frame in Annex B, as VtencEncode hands it out
    u8* packet;
};

// Sets a numeric session property; the encoder refusing it is only warned about
static void VtencSetNumber(VTCompressionSessionRef session, CFStringRef key, SInt64 value) {
    CFNumberRef number = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &value);
    OSStatus status = VTSessionSetProperty(session, key, number);
    CFRelease(number);
    if (status != noErr) {
        const char* name = CFStringGetCStringPtr(key, kCFStringEncodingUTF8);
        KWARN("[vtenc] Encoder took no %s: %d", name ? name : "property", (int)status);
    }
}

// Sets a session property; the encoder refusing it is only warned about
static void VtencSet(VTCompressionSessionRef session, CFStringRef key, CFTypeRef value) {
    OSStatus status = VTSessionSetProperty(session, key, value);
    if (status != noErr) {
        const char* name = CFStringGetCStringPtr(key, kCFStringEncodingUTF8);
        KWARN("[vtenc] Encoder took no %s: %d", name ? name : "property", (int)status);
    }
}

// Makes a session on the hardware HEVC encoder; with `low_latency`, its rate control keeps each frame near its share
// of the bitrate
// Returns null, without logging, when this Mac cannot make one
static VTCompressionSessionRef VtencCreateSession(const VtencSettings* settings, b32 low_latency) {
    CFMutableDictionaryRef specification =
        CFDictionaryCreateMutable(kCFAllocatorDefault, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(specification, kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder, kCFBooleanTrue);
    
    if (low_latency) {
        CFDictionarySetValue(specification, kVTVideoEncoderSpecification_EnableLowLatencyRateControl, kCFBooleanTrue);
    }

    VTCompressionSessionRef session = nullptr;
    OSStatus status = VTCompressionSessionCreate(kCFAllocatorDefault, (i32)settings->width, (i32)settings->height, kCMVideoCodecType_HEVC,
                                                 specification, nullptr, nullptr, nullptr, nullptr, &session);
    CFRelease(specification);

    return status == noErr ? session : nullptr;
}

Vtenc* VtencOpen(ArenaAllocator* arena, const VtencSettings* settings) {
    b32 low_latency = true;
    VTCompressionSessionRef session = VtencCreateSession(settings, true);
    if (!session) {
        low_latency = false;
        session = VtencCreateSession(settings, false);
    }

    if (!session) {
        KERROR("[vtenc] This Mac has no hardware encoder for HEVC at %ux%u", settings->width, settings->height);
        return nullptr;
    }

    VtencSet(session, kVTCompressionPropertyKey_RealTime, kCFBooleanTrue);
    VtencSet(session, kVTCompressionPropertyKey_ProfileLevel, kVTProfileLevel_HEVC_Main_AutoLevel);
    VtencSet(session, kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse);
    if (!low_latency) {
        // The low-latency rate control favours speed already, and refuses being told to
        VtencSet(session, kVTCompressionPropertyKey_PrioritizeEncodingSpeedOverQuality, kCFBooleanTrue);
    }

    VtencSetNumber(session, kVTCompressionPropertyKey_AverageBitRate, (SInt64)settings->bits_per_second);
    VtencSetNumber(session, kVTCompressionPropertyKey_ExpectedFrameRate, (SInt64)settings->frames_per_second);
    // No keyframes of the encoder's own; one comes only when asked for, as when someone joins or loses a frame
    VtencSetNumber(session, kVTCompressionPropertyKey_MaxKeyFrameInterval, 0);
    VtencSetNumber(session, kVTCompressionPropertyKey_MaxKeyFrameIntervalDuration, 0);
    VtencSet(session, kVTCompressionPropertyKey_ColorPrimaries, kCMFormatDescriptionColorPrimaries_ITU_R_709_2);
    VtencSet(session, kVTCompressionPropertyKey_TransferFunction, kCMFormatDescriptionTransferFunction_ITU_R_709_2);
    VtencSet(session, kVTCompressionPropertyKey_YCbCrMatrix, kCMFormatDescriptionYCbCrMatrix_ITU_R_709_2);
    if (!low_latency) {
        // Without the low-latency rate control, a limit over each second keeps the rate from running away
        SInt64 bytes_per_second = (SInt64)settings->bits_per_second / 8;
        SInt64 one_second = 1;
        CFNumberRef bytes = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &bytes_per_second);
        CFNumberRef seconds = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &one_second);
        CFTypeRef limits[2] = {bytes, seconds};
        CFArrayRef limit_array = CFArrayCreate(kCFAllocatorDefault, limits, 2, &kCFTypeArrayCallBacks);
        VtencSet(session, kVTCompressionPropertyKey_DataRateLimits, limit_array);
        CFRelease(limit_array);
        CFRelease(seconds);
        CFRelease(bytes);
    }

    VTCompressionSessionPrepareToEncodeFrames(session);

    Vtenc* encoder = ArenaPush(arena, Vtenc);
    encoder->session = session;
    encoder->settings = *settings;
    encoder->low_latency = low_latency;
    encoder->sample = ArenaPushArrayNoZero(arena, u8, KRAFT_VTENC_PACKET_BYTES);
    encoder->packet = ArenaPushArrayNoZero(arena, u8, KRAFT_VTENC_PACKET_BYTES);
    KINFO("[vtenc] HEVC Main BT.709, %ux%u, %.1f Mbit/s at %u frames a second%s", settings->width, settings->height,
          (f64)settings->bits_per_second / 1e6, settings->frames_per_second, low_latency ? ", low-latency rate control" : "");

    return encoder;
}

// Appends a start code and `unit` to the packet at `written`; returns false when it does not fit
static b32 VtencAppendUnit(Vtenc* encoder, u32* written, const u8* unit, u64 size) {
    if (*written + 4 + size > KRAFT_VTENC_PACKET_BYTES) {
        return false;
    }

    u8* out = encoder->packet + *written;
    out[0] = 0;
    out[1] = 0;
    out[2] = 0;
    out[3] = 1;
    MemCpy(out + 4, unit, size);
    *written += 4 + (u32)size;

    return true;
}

b32 VtencEncode(Vtenc* encoder, void* pixel_buffer, b32 force_keyframe, VtencPacket* out_packet) {
    MemZero(out_packet, sizeof(*out_packet));
    if (pixel_buffer && pixel_buffer != (void*)encoder->last_input) {
        if (encoder->last_input) {
            CVPixelBufferRelease(encoder->last_input);
        }

        encoder->last_input = CVPixelBufferRetain((CVPixelBufferRef)pixel_buffer);
    }

    if (!encoder->last_input) {
        return false;
    }

    CMTime time = CMTimeMake((i64)encoder->frame_count++, (i32)encoder->settings.frames_per_second);
    CFDictionaryRef options = nullptr;
    if (force_keyframe) {
        const void* keys[1] = {kVTEncodeFrameOptionKey_ForceKeyFrame};
        const void* values[1] = {kCFBooleanTrue};
        options = CFDictionaryCreate(kCFAllocatorDefault, keys, values, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    }

    Vtenc* target = encoder;
    encoder->encoded = nullptr;
    encoder->encode_status = noErr;
    encoder->dropped = false;
    VTEncodeInfoFlags flags = 0;
    OSStatus status = VTCompressionSessionEncodeFrameWithOutputHandler(
        encoder->session, encoder->last_input, time, kCMTimeInvalid, options, &flags,
        ^(OSStatus frame_status, VTEncodeInfoFlags frame_flags, CMSampleBufferRef sample) {
          target->encode_status = frame_status;
          target->dropped = (frame_flags & kVTEncodeInfo_FrameDropped) != 0;
          if (frame_status == noErr && sample && !target->encoded) {
              target->encoded = (CMSampleBufferRef)CFRetain(sample);
          }
        });
    
    if (options) {
        CFRelease(options);
    }

    if (status == noErr) {
        status = VTCompressionSessionCompleteFrames(encoder->session, time);
    }

    if (status != noErr || encoder->encode_status != noErr) {
        KERROR("[vtenc] the frame could not be encoded: %d, %d", (int)status, (int)encoder->encode_status);
        if (encoder->encoded) {
            CFRelease(encoder->encoded);
            encoder->encoded = nullptr;
        }

        return false;
    }

    if (!encoder->encoded || encoder->dropped) {
        // The rate control dropped the frame: there is nothing to send, which is not a failure
        if (encoder->encoded) {
            CFRelease(encoder->encoded);
            encoder->encoded = nullptr;
        }

        return true;
    }

    CMSampleBufferRef sample = encoder->encoded;
    encoder->encoded = nullptr;
    b32 keyframe = true;
    CFArrayRef attachments = CMSampleBufferGetSampleAttachmentsArray(sample, false);
    if (attachments && CFArrayGetCount(attachments) > 0) {
        CFDictionaryRef attachment = (CFDictionaryRef)CFArrayGetValueAtIndex(attachments, 0);
        CFBooleanRef not_sync = (CFBooleanRef)CFDictionaryGetValue(attachment, kCMSampleAttachmentKey_NotSync);
        keyframe = !not_sync || !CFBooleanGetValue(not_sync);
    }

    // VideoToolbox writes each unit after its length; Annex B puts a start code in the length's place
    // A keyframe also carries the parameter sets, which VideoToolbox keeps in the sample's format description
    b32 fits = true;
    u32 written = 0;
    CMFormatDescriptionRef format = CMSampleBufferGetFormatDescription(sample);
    int length_bytes = 4;
    if (keyframe) {
        size_t set_count = 0;
        CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(format, 0, nullptr, nullptr, &set_count, &length_bytes);
        for (size_t index = 0; index < set_count && fits; index++) {
            const u8* set = nullptr;
            size_t set_size = 0;
            if (CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(format, index, &set, &set_size, nullptr, nullptr) == noErr) {
                fits = VtencAppendUnit(encoder, &written, set, set_size);
            }
        }
    } else {
        CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(format, 0, nullptr, nullptr, nullptr, &length_bytes);
    }

    CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample);
    size_t sample_size = block ? CMBlockBufferGetDataLength(block) : 0;
    fits = fits && sample_size <= KRAFT_VTENC_PACKET_BYTES && length_bytes >= 1 && length_bytes <= 4 &&
           CMBlockBufferCopyDataBytes(block, 0, sample_size, encoder->sample) == kCMBlockBufferNoErr;
    for (size_t at = 0; fits && at + (size_t)length_bytes <= sample_size;) {
        u64 unit_size = 0;
        for (int byte = 0; byte < length_bytes; byte++) {
            unit_size = (unit_size << 8) | encoder->sample[at + byte];
        }
        at += (size_t)length_bytes;
        fits = at + unit_size <= sample_size && VtencAppendUnit(encoder, &written, encoder->sample + at, unit_size);
        at += unit_size;
    }

    CFRelease(sample);

    if (!fits) {
        KERROR("[vtenc] A frame of %zu bytes does not fit the %u kept for one", sample_size, KRAFT_VTENC_PACKET_BYTES);
        return false;
    }

    out_packet->data = encoder->packet;
    out_packet->size = written;
    out_packet->keyframe = keyframe;

    return true;
}

void VtencClose(Vtenc* encoder) {
    if (!encoder) {
        return;
    }

    if (encoder->session) {
        VTCompressionSessionCompleteFrames(encoder->session, kCMTimeInvalid);
        VTCompressionSessionInvalidate(encoder->session);
        CFRelease(encoder->session);
        encoder->session = nullptr;
    }

    if (encoder->last_input) {
        CVPixelBufferRelease(encoder->last_input);
        encoder->last_input = nullptr;
    }
}

} // namespace kraft
