#include <media/kraft_nvenc.h>

#include <d3d11_1.h>
#include <nvenc/nvEncodeAPI.h>

namespace kraft {

struct Nvenc {
    // nvEncodeAPI64.dll, which comes with NVIDIA's driver
    HMODULE library;
    NV_ENCODE_API_FUNCTION_LIST api;
    void* session;

    // The input texture as registered with the encoder
    NV_ENC_REGISTERED_PTR registered_input;

    // The output buffer each frame is encoded into
    NV_ENC_OUTPUT_PTR bitstream;

    // The input mapped for the frame being encoded, until NvencReleasePacket
    NV_ENC_INPUT_PTR mapped_input;
    NV_ENC_BUFFER_FORMAT mapped_format;

    NV_ENC_CONFIG config;
    u32 width;
    u32 height;

    // The number of the next frame, counted from 0 as NvencInvalidateFrames counts them
    u64 frame_index;

    // The output buffer is locked for the packet handed out last, until NvencReleasePacket
    b32 holds_packet;

    // The GPU can take a lost frame out of use, and there is more than one reference frame to fall back on
    b32 can_invalidate;
};

static const char* NvencStatusName(NVENCSTATUS status) {
    switch (status) {
    case NV_ENC_SUCCESS:                      return "success";
    case NV_ENC_ERR_NO_ENCODE_DEVICE:         return "no encode device";
    case NV_ENC_ERR_UNSUPPORTED_DEVICE:       return "unsupported device";
    case NV_ENC_ERR_INVALID_ENCODERDEVICE:    return "invalid encoder device";
    case NV_ENC_ERR_INVALID_DEVICE:           return "invalid device";
    case NV_ENC_ERR_DEVICE_NOT_EXIST:         return "device does not exist";
    case NV_ENC_ERR_INVALID_PTR:              return "invalid pointer";
    case NV_ENC_ERR_INVALID_PARAM:            return "invalid parameter";
    case NV_ENC_ERR_INVALID_CALL:             return "invalid call";
    case NV_ENC_ERR_OUT_OF_MEMORY:            return "out of memory";
    case NV_ENC_ERR_ENCODER_NOT_INITIALIZED:  return "encoder not initialized";
    case NV_ENC_ERR_UNSUPPORTED_PARAM:        return "unsupported parameter";
    case NV_ENC_ERR_INVALID_VERSION:          return "invalid version";
    case NV_ENC_ERR_ENCODER_BUSY:             return "encoder busy";
    case NV_ENC_ERR_NEED_MORE_INPUT:          return "need more input";
    case NV_ENC_ERR_GENERIC:                  return "generic error";
    case NV_ENC_ERR_INCOMPATIBLE_CLIENT_KEY:  return "incompatible client key";
    case NV_ENC_ERR_UNIMPLEMENTED:            return "unimplemented";
    case NV_ENC_ERR_RESOURCE_REGISTER_FAILED: return "resource register failed";
    case NV_ENC_ERR_RESOURCE_NOT_REGISTERED:  return "resource not registered";
    case NV_ENC_ERR_RESOURCE_NOT_MAPPED:      return "resource not mapped";
    default:                                  return "unknown error";
    }
}

// Logs that `what` failed, with the status and the driver's own message when it gives one
static void NvencLogFailure(Nvenc* encoder, const char* what, NVENCSTATUS status) {
    const char* detail = "";
    if (encoder->session && encoder->api.nvEncGetLastErrorString) {
        const char* last = encoder->api.nvEncGetLastErrorString(encoder->session);
        if (last && last[0]) {
            detail = last;
        }
    }

    KERROR("[nvenc] %s failed: %s (%d) %s", what, NvencStatusName(status), (int)status, detail);
}

// P1 to P7; anything outside 1 to 6 gives P7
static GUID NvencPresetGuid(u32 preset) {
    switch (preset) {
    case 1:  return NV_ENC_PRESET_P1_GUID;
    case 2:  return NV_ENC_PRESET_P2_GUID;
    case 3:  return NV_ENC_PRESET_P3_GUID;
    case 4:  return NV_ENC_PRESET_P4_GUID;
    case 5:  return NV_ENC_PRESET_P5_GUID;
    case 6:  return NV_ENC_PRESET_P6_GUID;
    default: return NV_ENC_PRESET_P7_GUID;
    }
}

Nvenc* NvencOpen(ArenaAllocator* arena, ID3D11Device* device, ID3D11Texture2D* input, const NvencSettings* settings) {
    Nvenc* encoder = ArenaPush(arena, Nvenc);
    encoder->width = settings->width;
    encoder->height = settings->height;

    encoder->library = LoadLibraryA("nvEncodeAPI64.dll");
    if (!encoder->library) {
        KERROR("[nvenc] nvEncodeAPI64.dll is not on this machine: it comes with NVIDIA's driver");
        return nullptr;
    }

    typedef NVENCSTATUS(NVENCAPI * GetMaxSupportedVersion)(u32*);
    typedef NVENCSTATUS(NVENCAPI * CreateInstance)(NV_ENCODE_API_FUNCTION_LIST*);
    GetMaxSupportedVersion get_max_supported_version = (GetMaxSupportedVersion)GetProcAddress(encoder->library, "NvEncodeAPIGetMaxSupportedVersion");
    CreateInstance create_instance = (CreateInstance)GetProcAddress(encoder->library, "NvEncodeAPICreateInstance");
    if (!get_max_supported_version || !create_instance) {
        KERROR("[nvenc] nvEncodeAPI64.dll does not have the functions kraft calls");
        NvencClose(encoder);

        return nullptr;
    }

    u32 driver_version = 0;
    u32 wanted_version = (NVENCAPI_MAJOR_VERSION << 4) | NVENCAPI_MINOR_VERSION;
    NVENCSTATUS status = get_max_supported_version(&driver_version);
    if (status != NV_ENC_SUCCESS || driver_version < wanted_version) {
        KERROR(
            "[nvenc] The driver speaks version %u.%u of the encoder and kraft needs %u.%u: update NVIDIA's driver",
            driver_version >> 4,
            driver_version & 0xF,
            (u32)NVENCAPI_MAJOR_VERSION,
            (u32)NVENCAPI_MINOR_VERSION
        );
        NvencClose(encoder);

        return nullptr;
    }

    encoder->api.version = NV_ENCODE_API_FUNCTION_LIST_VER;
    status = create_instance(&encoder->api);
    if (status != NV_ENC_SUCCESS) {
        NvencLogFailure(encoder, "NvEncodeAPICreateInstance", status);
        NvencClose(encoder);
        return nullptr;
    }

    NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS session_parameters = {};
    session_parameters.version = NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS_VER;
    session_parameters.deviceType = NV_ENC_DEVICE_TYPE_DIRECTX;
    session_parameters.device = device;
    session_parameters.apiVersion = NVENCAPI_VERSION;
    status = encoder->api.nvEncOpenEncodeSessionEx(&session_parameters, &encoder->session);
    if (status != NV_ENC_SUCCESS) {
        NvencLogFailure(encoder, "opening a session", status);
        encoder->session = nullptr;
        NvencClose(encoder);

        return nullptr;
    }

    if (settings->hdr) {
        NV_ENC_CAPS_PARAM capability = {};
        capability.version = NV_ENC_CAPS_PARAM_VER;
        capability.capsToQuery = NV_ENC_CAPS_SUPPORT_10BIT_ENCODE;
        int supports_10_bit = 0;
        status = encoder->api.nvEncGetEncodeCaps(encoder->session, NV_ENC_CODEC_HEVC_GUID, &capability, &supports_10_bit);
        if (status != NV_ENC_SUCCESS || !supports_10_bit) {
            KERROR("[nvenc] This GPU does not encode 10-bit HEVC");
            NvencClose(encoder);

            return nullptr;
        }
    }

    NV_ENC_CAPS_PARAM invalidation_capability = {};
    invalidation_capability.version = NV_ENC_CAPS_PARAM_VER;
    invalidation_capability.capsToQuery = NV_ENC_CAPS_SUPPORT_REF_PIC_INVALIDATION;
    int supports_invalidation = 0;
    encoder->api.nvEncGetEncodeCaps(encoder->session, NV_ENC_CODEC_HEVC_GUID, &invalidation_capability, &supports_invalidation);
    encoder->can_invalidate = supports_invalidation != 0 && settings->reference_frames > 1;

    GUID preset = NvencPresetGuid(settings->preset);
    NV_ENC_TUNING_INFO tuning = NV_ENC_TUNING_INFO_ULTRA_LOW_LATENCY;
    NV_ENC_PRESET_CONFIG* preset_config = ArenaPush(arena, NV_ENC_PRESET_CONFIG);
    preset_config->version = NV_ENC_PRESET_CONFIG_VER;
    preset_config->presetCfg.version = NV_ENC_CONFIG_VER;
    status = encoder->api.nvEncGetEncodePresetConfigEx(encoder->session, NV_ENC_CODEC_HEVC_GUID, preset, tuning, preset_config);
    if (status != NV_ENC_SUCCESS) {
        NvencLogFailure(encoder, "Reading the preset", status);
        NvencClose(encoder);

        return nullptr;
    }

    // No B-frames and no periodic keyframes: every frame leaves as soon as it is encoded, and a keyframe comes only
    // when asked for
    // Constant bitrate with a rate control buffer of one frame, so no frame is much larger than its share
    NV_ENC_CONFIG* config = &encoder->config;
    *config = preset_config->presetCfg;
    config->version = NV_ENC_CONFIG_VER;
    config->profileGUID = settings->hdr ? NV_ENC_HEVC_PROFILE_MAIN10_GUID : NV_ENC_HEVC_PROFILE_MAIN_GUID;
    config->gopLength = NVENC_INFINITE_GOPLENGTH;
    config->frameIntervalP = 1;
    config->rcParams.rateControlMode = NV_ENC_PARAMS_RC_CBR;
    config->rcParams.averageBitRate = settings->bits_per_second;
    config->rcParams.maxBitRate = settings->bits_per_second;
    config->rcParams.vbvBufferSize = settings->bits_per_second / settings->frames_per_second;
    config->rcParams.vbvInitialDelay = config->rcParams.vbvBufferSize;

    NV_ENC_CONFIG_HEVC* hevc = &config->encodeCodecConfig.hevcConfig;
    hevc->idrPeriod = NVENC_INFINITE_GOPLENGTH;
    hevc->repeatSPSPPS = 1;
    hevc->chromaFormatIDC = 1;
    hevc->pixelBitDepthMinus8 = settings->hdr ? 2 : 0;
    if (settings->reference_frames > 1) {
        hevc->maxNumRefFramesInDPB = settings->reference_frames;
    }

    hevc->hevcVUIParameters.videoSignalTypePresentFlag = 1;
    hevc->hevcVUIParameters.videoFormat = NV_ENC_VUI_VIDEO_FORMAT_UNSPECIFIED;
    hevc->hevcVUIParameters.videoFullRangeFlag = 0;
    hevc->hevcVUIParameters.colourDescriptionPresentFlag = 1;
    if (settings->hdr) {
        hevc->hevcVUIParameters.colourPrimaries = NV_ENC_VUI_COLOR_PRIMARIES_BT2020;
        hevc->hevcVUIParameters.transferCharacteristics = NV_ENC_VUI_TRANSFER_CHARACTERISTIC_SMPTE2084;
        hevc->hevcVUIParameters.colourMatrix = NV_ENC_VUI_MATRIX_COEFFS_BT2020_NCL;
    } else {
        hevc->hevcVUIParameters.colourPrimaries = NV_ENC_VUI_COLOR_PRIMARIES_BT709;
        hevc->hevcVUIParameters.transferCharacteristics = NV_ENC_VUI_TRANSFER_CHARACTERISTIC_BT709;
        hevc->hevcVUIParameters.colourMatrix = NV_ENC_VUI_MATRIX_COEFFS_BT709;
    }

    NV_ENC_INITIALIZE_PARAMS* initialize = ArenaPush(arena, NV_ENC_INITIALIZE_PARAMS);
    initialize->version = NV_ENC_INITIALIZE_PARAMS_VER;
    initialize->encodeGUID = NV_ENC_CODEC_HEVC_GUID;
    initialize->presetGUID = preset;
    initialize->tuningInfo = tuning;
    initialize->encodeWidth = settings->width;
    initialize->encodeHeight = settings->height;
    initialize->darWidth = settings->width;
    initialize->darHeight = settings->height;
    initialize->maxEncodeWidth = settings->width;
    initialize->maxEncodeHeight = settings->height;
    initialize->frameRateNum = settings->frames_per_second;
    initialize->frameRateDen = 1;
    initialize->enableEncodeAsync = 0;
    initialize->enablePTD = 1;
    initialize->encodeConfig = config;
    status = encoder->api.nvEncInitializeEncoder(encoder->session, initialize);
    if (status != NV_ENC_SUCCESS) {
        NvencLogFailure(encoder, "initializing the encoder", status);
        NvencClose(encoder);
        return nullptr;
    }

    NV_ENC_CREATE_BITSTREAM_BUFFER bitstream = {};
    bitstream.version = NV_ENC_CREATE_BITSTREAM_BUFFER_VER;
    status = encoder->api.nvEncCreateBitstreamBuffer(encoder->session, &bitstream);
    if (status != NV_ENC_SUCCESS) {
        NvencLogFailure(encoder, "Making the output buffer", status);
        NvencClose(encoder);

        return nullptr;
    }

    encoder->bitstream = bitstream.bitstreamBuffer;

    NV_ENC_REGISTER_RESOURCE registration = {};
    registration.version = NV_ENC_REGISTER_RESOURCE_VER;
    registration.resourceType = NV_ENC_INPUT_RESOURCE_TYPE_DIRECTX;
    registration.resourceToRegister = input;
    registration.width = settings->width;
    registration.height = settings->height;
    registration.bufferFormat = settings->hdr ? NV_ENC_BUFFER_FORMAT_ABGR10 : NV_ENC_BUFFER_FORMAT_ARGB;
    registration.bufferUsage = NV_ENC_INPUT_IMAGE;
    status = encoder->api.nvEncRegisterResource(encoder->session, &registration);
    if (status != NV_ENC_SUCCESS) {
        NvencLogFailure(encoder, "Registering the input texture", status);
        NvencClose(encoder);

        return nullptr;
    }

    encoder->registered_input = registration.registeredResource;

    KINFO(
        "[nvenc] HEVC %s, %ux%u, preset P%u, %.1f Mbit/s at %u frames a second, driver encoder version %u.%u",
        settings->hdr ? "Main10 PQ BT.2020" : "Main BT.709",
        settings->width,
        settings->height,
        settings->preset,
        (f64)settings->bits_per_second / 1000000.0,
        settings->frames_per_second,
        driver_version >> 4,
        driver_version & 0xF
    );

    if (settings->reference_frames > 1) {
        KINFO("[nvenc] Keeps %u frames to predict from; %s", settings->reference_frames, encoder->can_invalidate ? "a lost one can be taken out of use" : "this GPU cannot take a lost one out of use");
    }

    return encoder;
}

b32 NvencEncode(Nvenc* encoder, b32 force_keyframe, NvencPacket* out_packet) {
    MemZero(out_packet, sizeof(*out_packet));
    if (encoder->holds_packet) {
        NvencReleasePacket(encoder);
    }

    NV_ENC_MAP_INPUT_RESOURCE map = {};
    map.version = NV_ENC_MAP_INPUT_RESOURCE_VER;
    map.registeredResource = encoder->registered_input;
    NVENCSTATUS status = encoder->api.nvEncMapInputResource(encoder->session, &map);
    if (status != NV_ENC_SUCCESS) {
        NvencLogFailure(encoder, "Mapping the input texture", status);
        return false;
    }

    encoder->mapped_input = map.mappedResource;
    encoder->mapped_format = map.mappedBufferFmt;

    // Static, as it is too large for a thread with a small stack; every encoder shares it, so only one may encode at a time
    static NV_ENC_PIC_PARAMS picture;
    MemZero(&picture, sizeof(picture));
    picture.version = NV_ENC_PIC_PARAMS_VER;
    picture.inputWidth = encoder->width;
    picture.inputHeight = encoder->height;
    picture.inputPitch = encoder->width;
    picture.inputBuffer = encoder->mapped_input;
    picture.bufferFmt = encoder->mapped_format;
    picture.outputBitstream = encoder->bitstream;
    picture.pictureStruct = NV_ENC_PIC_STRUCT_FRAME;
    picture.inputTimeStamp = encoder->frame_index;
    picture.encodePicFlags = force_keyframe ? (NV_ENC_PIC_FLAG_FORCEIDR | NV_ENC_PIC_FLAG_OUTPUT_SPSPPS) : 0;
    status = encoder->api.nvEncEncodePicture(encoder->session, &picture);
    if (status != NV_ENC_SUCCESS) {
        NvencLogFailure(encoder, "encoding a frame", status);
        encoder->api.nvEncUnmapInputResource(encoder->session, encoder->mapped_input);
        encoder->mapped_input = nullptr;

        return false;
    }

    encoder->frame_index++;

    // Static for the same reason, and shared the same way
    static NV_ENC_LOCK_BITSTREAM lock;
    MemZero(&lock, sizeof(lock));
    lock.version = NV_ENC_LOCK_BITSTREAM_VER;
    lock.outputBitstream = encoder->bitstream;
    lock.doNotWait = 0;
    status = encoder->api.nvEncLockBitstream(encoder->session, &lock);
    if (status != NV_ENC_SUCCESS) {
        NvencLogFailure(encoder, "reading the encoded frame", status);
        encoder->api.nvEncUnmapInputResource(encoder->session, encoder->mapped_input);
        encoder->mapped_input = nullptr;

        return false;
    }

    encoder->holds_packet = true;

    out_packet->data = (const u8*)lock.bitstreamBufferPtr;
    out_packet->size = lock.bitstreamSizeInBytes;
    out_packet->keyframe = lock.pictureType == NV_ENC_PIC_TYPE_IDR;
    out_packet->average_qp = lock.frameAvgQP;
    return true;
}

void NvencReleasePacket(Nvenc* encoder) {
    if (!encoder->holds_packet) {
        return;
    }

    encoder->api.nvEncUnlockBitstream(encoder->session, encoder->bitstream);
    encoder->api.nvEncUnmapInputResource(encoder->session, encoder->mapped_input);
    encoder->mapped_input = nullptr;
    encoder->holds_packet = false;
}

b32 NvencInvalidateFrames(Nvenc* encoder, u64 first_frame, u64 last_frame) {
    if (!encoder->can_invalidate) {
        return false;
    }

    for (u64 frame = first_frame; frame <= last_frame; frame++) {
        NVENCSTATUS status = encoder->api.nvEncInvalidateRefFrames(encoder->session, frame);
        if (status != NV_ENC_SUCCESS) {
            NvencLogFailure(encoder, "Taking a frame out of use", status);
            return false;
        }
    }

    return true;
}

void NvencClose(Nvenc* encoder) {
    if (!encoder) {
        return;
    }

    if (encoder->session) {
        NvencReleasePacket(encoder);
        if (encoder->registered_input) {
            encoder->api.nvEncUnregisterResource(encoder->session, encoder->registered_input);
            encoder->registered_input = nullptr;
        }

        if (encoder->bitstream) {
            encoder->api.nvEncDestroyBitstreamBuffer(encoder->session, encoder->bitstream);
            encoder->bitstream = nullptr;
        }

        encoder->api.nvEncDestroyEncoder(encoder->session);
        encoder->session = nullptr;
    }

    if (encoder->library) {
        FreeLibrary(encoder->library);
        encoder->library = nullptr;
    }
}

} // namespace kraft
