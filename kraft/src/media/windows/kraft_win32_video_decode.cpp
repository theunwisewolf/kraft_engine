#include <media/kraft_video_decode.h>
#include <media/kraft_hevc.h>

#include <d3d11_1.h>
#include <dxva.h>

namespace kraft {

// DXVA's names for the two HEVC profiles, written out so that a program links without dxguid.lib
static const GUID g_decoder_profile_hevc_main = {0x5b11d51b, 0x2f4c, 0x4452, {0xbc, 0xc3, 0x09, 0xf2, 0xa1, 0x16, 0x0c, 0xc0}};
static const GUID g_decoder_profile_hevc_main10 = {0x107af0e0, 0xef1a, 0x4d19, {0xab, 0xa8, 0x67, 0xa1, 0x63, 0x07, 0x3d, 0x13}};

#define KRAFT_DECODER_MAX_SURFACES 17
#define KRAFT_DECODER_MAX_UNITS 128
#define KRAFT_DECODER_MAX_SLICES 64
#define KRAFT_DECODER_NO_PICTURE 0xFF

struct DecoderSurface {
    // A later picture may still be predicted from this one
    b32 reference;
    i32 picture_order_count;
};

struct VideoDecoder {
    ID3D11Device* device;
    ID3D11DeviceContext* context;
    ID3D11VideoDevice* video_device;
    ID3D11VideoContext* video_context;
    HevcParser* parser;

    ID3D11VideoDecoder* video_decoder;

    // One array texture with a picture in each slice; `views` and `pictures` go with the slices
    ID3D11Texture2D* surfaces;
    ID3D11VideoDecoderOutputView* views[KRAFT_DECODER_MAX_SURFACES];
    DecoderSurface pictures[KRAFT_DECODER_MAX_SURFACES];
    u32 surface_count;

    // What VideoDecoderReadPicture reads a whole picture back through, made the first time it is needed
    ID3D11Texture2D* staging;

    // What VideoDecoderWaitForPicture reads a 64x64 corner back through
    ID3D11Texture2D* wait_staging;

    GUID profile;
    DXGI_FORMAT format;

    // The stream's coded size
    u32 coded_width;
    u32 coded_height;

    // The coded size rounded up to a multiple of 128
    u32 surface_width;
    u32 surface_height;
    b32 ten_bit;

    // The order count of the last picture that moved the count's high bits along, to work out the next one from
    i32 previous_order_count_lsb;
    i32 previous_order_count_msb;

    // Something has been decoded since the surfaces were made
    b32 decoded_any;

    // Numbers each frame's status report for the driver
    u32 report_number;
    b32 conceal;
    b32 missed_reference;
};

static void DecoderReleaseSurfaces(VideoDecoder* decoder) {
    for (u32 index = 0; index < KRAFT_DECODER_MAX_SURFACES; index++) {
        KRAFT_MEDIA_RELEASE(decoder->views[index]);
        decoder->pictures[index] = {};
    }

    KRAFT_MEDIA_RELEASE(decoder->staging);
    KRAFT_MEDIA_RELEASE(decoder->wait_staging);
    KRAFT_MEDIA_RELEASE(decoder->surfaces);
    KRAFT_MEDIA_RELEASE(decoder->video_decoder);
    decoder->surface_count = 0;
}

VideoDecoder* VideoDecoderOpen(ArenaAllocator* arena, ID3D11Device* device, ID3D11DeviceContext* context) {
    VideoDecoder* decoder = ArenaPush(arena, VideoDecoder);
    decoder->device = device;
    decoder->context = context;
    decoder->parser = ArenaPush(arena, HevcParser);

    HRESULT result = device->QueryInterface(__uuidof(ID3D11VideoDevice), (void**)&decoder->video_device);
    if (SUCCEEDED(result)) {
        result = context->QueryInterface(__uuidof(ID3D11VideoContext), (void**)&decoder->video_context);
    }

    if (FAILED(result)) {
        KERROR("[decode] this GPU's driver has no Direct3D 11 video decoding: 0x%08X", (unsigned)result);
        VideoDecoderClose(decoder);
        return nullptr;
    }

    return decoder;
}

// Makes the hardware decoder and its surfaces for a sequence, or keeps the ones it has when they still fit
// Returns false, with the reason logged, when this GPU cannot decode the stream
static b32 DecoderConfigure(VideoDecoder* decoder, const HevcSps* sps) {
    if (sps->bit_depth_luma_minus8 != 0 && sps->bit_depth_luma_minus8 != 2) {
        KERROR("[decode] The stream is %u bits a sample; kraft decodes 8 and 10", sps->bit_depth_luma_minus8 + 8);
        return false;
    }

    b32 ten_bit = sps->bit_depth_luma_minus8 == 2;
    u32 wanted_surfaces = sps->sps_max_dec_pic_buffering_minus1 + 1 + 2;
    if (wanted_surfaces > KRAFT_DECODER_MAX_SURFACES) {
        wanted_surfaces = KRAFT_DECODER_MAX_SURFACES;
    }

    if (decoder->video_decoder && decoder->coded_width == sps->pic_width_in_luma_samples && decoder->coded_height == sps->pic_height_in_luma_samples && decoder->ten_bit == ten_bit &&
        decoder->surface_count >= wanted_surfaces) {
        return true;
    }

    DecoderReleaseSurfaces(decoder);
    decoder->ten_bit = ten_bit;
    decoder->profile = ten_bit ? g_decoder_profile_hevc_main10 : g_decoder_profile_hevc_main;
    decoder->format = ten_bit ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12;
    decoder->coded_width = sps->pic_width_in_luma_samples;
    decoder->coded_height = sps->pic_height_in_luma_samples;
    // Surfaces a multiple of 128 wide and high leave every coding tool the room it may reach into
    decoder->surface_width = (decoder->coded_width + 127) & ~127u;
    decoder->surface_height = (decoder->coded_height + 127) & ~127u;

    BOOL format_supported = FALSE;
    HRESULT result = decoder->video_device->CheckVideoDecoderFormat(&decoder->profile, decoder->format, &format_supported);
    if (FAILED(result) || !format_supported) {
        KERROR("[decode] This GPU does not decode HEVC %s", ten_bit ? "Main10" : "Main");
        return false;
    }

    D3D11_VIDEO_DECODER_DESC decoder_description = {};
    decoder_description.Guid = decoder->profile;
    decoder_description.SampleWidth = decoder->coded_width;
    decoder_description.SampleHeight = decoder->coded_height;
    decoder_description.OutputFormat = decoder->format;

    // Of the ways the driver offers to be handed a stream, picks the one that takes whole slices as they are in it
    UINT configuration_count = 0;
    D3D11_VIDEO_DECODER_CONFIG configuration = {};
    b32 found_configuration = false;
    result = decoder->video_device->GetVideoDecoderConfigCount(&decoder_description, &configuration_count);
    for (UINT index = 0; SUCCEEDED(result) && index < configuration_count && !found_configuration; index++) {
        D3D11_VIDEO_DECODER_CONFIG candidate = {};
        if (SUCCEEDED(decoder->video_device->GetVideoDecoderConfig(&decoder_description, index, &candidate)) && candidate.ConfigBitstreamRaw == 1) {
            configuration = candidate;
            found_configuration = true;
        }
    }

    if (!found_configuration) {
        KERROR("[decode] The driver offers no way to hand it whole HEVC slices");
        return false;
    }

    result = decoder->video_device->CreateVideoDecoder(&decoder_description, &configuration, &decoder->video_decoder);
    if (FAILED(result)) {
        KERROR("[decode] No decoder for %ux%u: 0x%08X", decoder->coded_width, decoder->coded_height, (unsigned)result);
        return false;
    }

    D3D11_TEXTURE2D_DESC surfaces_description = {};
    surfaces_description.Width = decoder->surface_width;
    surfaces_description.Height = decoder->surface_height;
    surfaces_description.MipLevels = 1;
    surfaces_description.ArraySize = wanted_surfaces;
    surfaces_description.Format = decoder->format;
    surfaces_description.SampleDesc.Count = 1;
    surfaces_description.Usage = D3D11_USAGE_DEFAULT;
    surfaces_description.BindFlags = D3D11_BIND_DECODER;
    result = decoder->device->CreateTexture2D(&surfaces_description, nullptr, &decoder->surfaces);
    for (u32 index = 0; SUCCEEDED(result) && index < wanted_surfaces; index++) {
        D3D11_VIDEO_DECODER_OUTPUT_VIEW_DESC view_description = {};
        view_description.DecodeProfile = decoder->profile;
        view_description.ViewDimension = D3D11_VDOV_DIMENSION_TEXTURE2D;
        view_description.Texture2D.ArraySlice = index;
        result = decoder->video_device->CreateVideoDecoderOutputView(decoder->surfaces, &view_description, &decoder->views[index]);
    }

    if (FAILED(result)) {
        KERROR("[decode] No surfaces to decode into: 0x%08X", (unsigned)result);
        DecoderReleaseSurfaces(decoder);
        return false;
    }

    decoder->surface_count = wanted_surfaces;
    decoder->decoded_any = false;

    KINFO(
        "[decode] HEVC %s, %ux%u coded, %u surfaces of %ux%u",
        ten_bit ? "Main10" : "Main",
        decoder->coded_width,
        decoder->coded_height,
        wanted_surfaces,
        decoder->surface_width,
        decoder->surface_height
    );

    return true;
}

// The surface holding the kept picture with this order count, or KRAFT_DECODER_NO_PICTURE
static u32 DecoderFindPicture(const VideoDecoder* decoder, i32 picture_order_count) {
    for (u32 index = 0; index < decoder->surface_count; index++) {
        if (decoder->pictures[index].reference && decoder->pictures[index].picture_order_count == picture_order_count) {
            return index;
        }
    }

    return KRAFT_DECODER_NO_PICTURE;
}

static b32 DecoderHolds(const i32* order_counts, u32 count, i32 wanted) {
    for (u32 index = 0; index < count; index++) {
        if (order_counts[index] == wanted) {
            return true;
        }
    }

    return false;
}

// Copies `size` bytes of `data` into the hardware decoder's buffer of `type`
// Returns false, with the reason logged, when the buffer cannot be had or is too small
static b32 DecoderFillBuffer(VideoDecoder* decoder, D3D11_VIDEO_DECODER_BUFFER_TYPE type, const void* data, u32 size) {
    UINT capacity = 0;
    void* buffer = nullptr;
    HRESULT result = decoder->video_context->GetDecoderBuffer(decoder->video_decoder, type, &capacity, &buffer);
    if (FAILED(result) || capacity < size) {
        KERROR("[decode] The decoder's buffer %d holds %u bytes and %u are needed: 0x%08X", (int)type, capacity, size, (unsigned)result);
        if (SUCCEEDED(result)) {
            decoder->video_context->ReleaseDecoderBuffer(decoder->video_decoder, type);
        }

        return false;
    }

    MemCpy(buffer, data, size);
    decoder->video_context->ReleaseDecoderBuffer(decoder->video_decoder, type);

    return true;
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
    const HevcUnit* slices[KRAFT_DECODER_MAX_SLICES];
    u32 slice_count = 0;
    HevcSliceHeader header = {};
    const HevcUnit* first_slice = nullptr;

    for (u32 index = 0; index < unit_count; index++) {
        const HevcUnit* unit = &units[index];
        if (unit->type == HEVC_UNIT_SPS) {
            if (!HevcParseSps(decoder->parser, unit)) {
                return false;
            }
        } else if (unit->type == HEVC_UNIT_PPS) {
            if (!HevcParsePps(decoder->parser, unit)) {
                return false;
            }
        } else if (HevcIsSlice(unit->type)) {
            HevcSliceHeader slice_header;
            if (!HevcParseSliceHeader(decoder->parser, unit, &slice_header)) {
                return false;
            }

            if (slice_header.first_slice_segment_in_pic_flag) {
                if (first_slice) {
                    KERROR("[decode] A packet holds more than one picture");
                    return false;
                }

                header = slice_header;
                first_slice = unit;
            }

            if (slice_count == KRAFT_DECODER_MAX_SLICES) {
                KERROR("[decode] A picture of more than %d slices", KRAFT_DECODER_MAX_SLICES);
                return false;
            }

            slices[slice_count++] = unit;
        }
    }

    if (!first_slice) {
        KERROR("[decode] A packet with no picture in it");
        return false;
    }

    const HevcPps* pps = &decoder->parser->pps[header.pps_id];
    const HevcSps* sps = &decoder->parser->sps[pps->sps_id];
    if (!DecoderConfigure(decoder, sps)) {
        return false;
    }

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

    // The pictures this one is predicted from, before and after it in order, and those kept only for later pictures
    // (HEVC clause 8.3.2)
    i32 before[KRAFT_HEVC_MAX_REFERENCES];
    i32 after[KRAFT_HEVC_MAX_REFERENCES];
    i32 kept_for_later[2 * KRAFT_HEVC_MAX_REFERENCES];
    u32 before_count = 0;
    u32 after_count = 0;
    u32 kept_for_later_count = 0;
    if (!instant_refresh) {
        const HevcShortTermSet* set = &header.short_term_set;
        for (u32 index = 0; index < set->negative_count; index++) {
            i32 referenced = order_count + set->negative_delta[index];
            if (set->negative_used[index]) {
                before[before_count++] = referenced;
            } else {
                kept_for_later[kept_for_later_count++] = referenced;
            }
        }

        for (u32 index = 0; index < set->positive_count; index++) {
            i32 referenced = order_count + set->positive_delta[index];
            if (set->positive_used[index]) {
                after[after_count++] = referenced;
            } else {
                kept_for_later[kept_for_later_count++] = referenced;
            }
        }
    }

    if (before_count > 8 || after_count > 8) {
        KERROR("[decode] A picture predicted from more pictures than a hardware decoder is told of");
        return false;
    }

    // The latest picture kept, noted before the set below lets go of pictures
    // After a run of lost frames the set names only pictures that never came, and concealing needs something to decode from
    u32 latest_kept = KRAFT_DECODER_NO_PICTURE;
    for (u32 index = 0; index < decoder->surface_count; index++) {
        if (decoder->pictures[index].reference && (latest_kept == KRAFT_DECODER_NO_PICTURE || decoder->pictures[index].picture_order_count > decoder->pictures[latest_kept].picture_order_count)) {
            latest_kept = index;
        }
    }

    // A kept picture the set leaves out is never used again, so its surface is free
    // A picture this one is predicted from that is not kept is a missed reference
    for (u32 index = 0; index < decoder->surface_count; index++) {
        DecoderSurface* picture = &decoder->pictures[index];
        if (picture->reference && !DecoderHolds(before, before_count, picture->picture_order_count) && !DecoderHolds(after, after_count, picture->picture_order_count) &&
            !DecoderHolds(kept_for_later, kept_for_later_count, picture->picture_order_count)) {
            picture->reference = false;
        }
    }

    for (u32 index = 0; index < before_count + after_count; index++) {
        i32 wanted = index < before_count ? before[index] : after[index - before_count];
        if (DecoderFindPicture(decoder, wanted) == KRAFT_DECODER_NO_PICTURE) {
            decoder->missed_reference = true;
        }
    }

    // What stands in for a missing reference when concealing: the latest picture still kept, or failing that the
    // latest from before the set let go
    u32 stand_in = KRAFT_DECODER_NO_PICTURE;
    for (u32 index = 0; index < decoder->surface_count; index++) {
        if (decoder->pictures[index].reference && (stand_in == KRAFT_DECODER_NO_PICTURE || decoder->pictures[index].picture_order_count > decoder->pictures[stand_in].picture_order_count)) {
            stand_in = index;
        }
    }

    if (decoder->missed_reference && decoder->conceal && stand_in == KRAFT_DECODER_NO_PICTURE && latest_kept != KRAFT_DECODER_NO_PICTURE) {
        decoder->pictures[latest_kept].reference = true;
        stand_in = latest_kept;
    }

    if (decoder->missed_reference && (!decoder->conceal || stand_in == KRAFT_DECODER_NO_PICTURE)) {
        return false;
    }

    u32 current = KRAFT_DECODER_NO_PICTURE;
    for (u32 index = 0; index < decoder->surface_count; index++) {
        if (!decoder->pictures[index].reference) {
            current = index;
            break;
        }
    }

    if (current == KRAFT_DECODER_NO_PICTURE) {
        KERROR("[decode] The stream keeps more pictures than it said it would");
        return false;
    }

    u32 min_coding_block_log2 = sps->log2_min_luma_coding_block_size_minus3 + 3;
    u32 coding_tree_block_log2 = min_coding_block_log2 + sps->log2_diff_max_min_luma_coding_block_size;
    u32 coding_tree_block_size = 1u << coding_tree_block_log2;
    u32 width_in_coding_tree_blocks = (sps->pic_width_in_luma_samples + coding_tree_block_size - 1) >> coding_tree_block_log2;
    u32 height_in_coding_tree_blocks = (sps->pic_height_in_luma_samples + coding_tree_block_size - 1) >> coding_tree_block_log2;

    DXVA_PicParams_HEVC parameters = {};
    parameters.PicWidthInMinCbsY = (USHORT)(sps->pic_width_in_luma_samples >> min_coding_block_log2);
    parameters.PicHeightInMinCbsY = (USHORT)(sps->pic_height_in_luma_samples >> min_coding_block_log2);
    parameters.chroma_format_idc = sps->chroma_format_idc;
    parameters.separate_colour_plane_flag = sps->separate_colour_plane_flag;
    parameters.bit_depth_luma_minus8 = sps->bit_depth_luma_minus8;
    parameters.bit_depth_chroma_minus8 = sps->bit_depth_chroma_minus8;
    parameters.log2_max_pic_order_cnt_lsb_minus4 = sps->log2_max_pic_order_cnt_lsb_minus4;
    parameters.CurrPic.bPicEntry = (UCHAR)current;
    parameters.sps_max_dec_pic_buffering_minus1 = (UCHAR)sps->sps_max_dec_pic_buffering_minus1;
    parameters.log2_min_luma_coding_block_size_minus3 = (UCHAR)sps->log2_min_luma_coding_block_size_minus3;
    parameters.log2_diff_max_min_luma_coding_block_size = (UCHAR)sps->log2_diff_max_min_luma_coding_block_size;
    parameters.log2_min_transform_block_size_minus2 = (UCHAR)sps->log2_min_luma_transform_block_size_minus2;
    parameters.log2_diff_max_min_transform_block_size = (UCHAR)sps->log2_diff_max_min_luma_transform_block_size;
    parameters.max_transform_hierarchy_depth_inter = (UCHAR)sps->max_transform_hierarchy_depth_inter;
    parameters.max_transform_hierarchy_depth_intra = (UCHAR)sps->max_transform_hierarchy_depth_intra;
    parameters.num_short_term_ref_pic_sets = (UCHAR)sps->num_short_term_ref_pic_sets;
    parameters.num_long_term_ref_pics_sps = (UCHAR)sps->num_long_term_ref_pics_sps;
    parameters.num_ref_idx_l0_default_active_minus1 = (UCHAR)pps->num_ref_idx_l0_default_active_minus1;
    parameters.num_ref_idx_l1_default_active_minus1 = (UCHAR)pps->num_ref_idx_l1_default_active_minus1;
    parameters.init_qp_minus26 = (CHAR)pps->init_qp_minus26;
    parameters.ucNumDeltaPocsOfRefRpsIdx = (UCHAR)header.predicted_from_set_size;
    parameters.wNumBitsForShortTermRPSInSlice = (USHORT)header.short_term_set_bits;

    parameters.scaling_list_enabled_flag = sps->scaling_list_enabled_flag;
    parameters.amp_enabled_flag = sps->amp_enabled_flag;
    parameters.sample_adaptive_offset_enabled_flag = sps->sample_adaptive_offset_enabled_flag;
    parameters.pcm_enabled_flag = sps->pcm_enabled_flag;
    parameters.pcm_sample_bit_depth_luma_minus1 = sps->pcm_sample_bit_depth_luma_minus1;
    parameters.pcm_sample_bit_depth_chroma_minus1 = sps->pcm_sample_bit_depth_chroma_minus1;
    parameters.log2_min_pcm_luma_coding_block_size_minus3 = sps->log2_min_pcm_luma_coding_block_size_minus3;
    parameters.log2_diff_max_min_pcm_luma_coding_block_size = sps->log2_diff_max_min_pcm_luma_coding_block_size;
    parameters.pcm_loop_filter_disabled_flag = sps->pcm_loop_filter_disabled_flag;
    parameters.long_term_ref_pics_present_flag = sps->long_term_ref_pics_present_flag;
    parameters.sps_temporal_mvp_enabled_flag = sps->sps_temporal_mvp_enabled_flag;
    parameters.strong_intra_smoothing_enabled_flag = sps->strong_intra_smoothing_enabled_flag;
    parameters.dependent_slice_segments_enabled_flag = pps->dependent_slice_segments_enabled_flag;
    parameters.output_flag_present_flag = pps->output_flag_present_flag;
    parameters.num_extra_slice_header_bits = pps->num_extra_slice_header_bits;
    parameters.sign_data_hiding_enabled_flag = pps->sign_data_hiding_enabled_flag;
    parameters.cabac_init_present_flag = pps->cabac_init_present_flag;

    parameters.constrained_intra_pred_flag = pps->constrained_intra_pred_flag;
    parameters.transform_skip_enabled_flag = pps->transform_skip_enabled_flag;
    parameters.cu_qp_delta_enabled_flag = pps->cu_qp_delta_enabled_flag;
    parameters.pps_slice_chroma_qp_offsets_present_flag = pps->pps_slice_chroma_qp_offsets_present_flag;
    parameters.weighted_pred_flag = pps->weighted_pred_flag;
    parameters.weighted_bipred_flag = pps->weighted_bipred_flag;
    parameters.transquant_bypass_enabled_flag = pps->transquant_bypass_enabled_flag;
    parameters.tiles_enabled_flag = pps->tiles_enabled_flag;
    parameters.entropy_coding_sync_enabled_flag = pps->entropy_coding_sync_enabled_flag;
    parameters.uniform_spacing_flag = pps->uniform_spacing_flag;
    parameters.loop_filter_across_tiles_enabled_flag = pps->loop_filter_across_tiles_enabled_flag;
    parameters.pps_loop_filter_across_slices_enabled_flag = pps->pps_loop_filter_across_slices_enabled_flag;
    parameters.deblocking_filter_override_enabled_flag = pps->deblocking_filter_override_enabled_flag;
    parameters.pps_deblocking_filter_disabled_flag = pps->pps_deblocking_filter_disabled_flag;
    parameters.lists_modification_present_flag = pps->lists_modification_present_flag;
    parameters.slice_segment_header_extension_present_flag = pps->slice_segment_header_extension_present_flag;
    parameters.IrapPicFlag = keyframe;
    parameters.IdrPicFlag = instant_refresh;
    parameters.IntraPicFlag = keyframe;

    parameters.pps_cb_qp_offset = (CHAR)pps->pps_cb_qp_offset;
    parameters.pps_cr_qp_offset = (CHAR)pps->pps_cr_qp_offset;
    if (pps->tiles_enabled_flag) {
        // The widths of all tile columns but the last, and the heights of all rows but the last, in coding tree blocks
        // Spread evenly, or as the stream gives them
        u32 column_count = pps->num_tile_columns_minus1 + 1;
        u32 row_count = pps->num_tile_rows_minus1 + 1;
        parameters.num_tile_columns_minus1 = (UCHAR)pps->num_tile_columns_minus1;
        parameters.num_tile_rows_minus1 = (UCHAR)pps->num_tile_rows_minus1;
        for (u32 column = 0; column + 1 < column_count; column++) {
            u32 width =
                pps->uniform_spacing_flag ? ((column + 1) * width_in_coding_tree_blocks) / column_count - (column * width_in_coding_tree_blocks) / column_count : pps->column_width_minus1[column] + 1;
            parameters.column_width_minus1[column] = (USHORT)(width - 1);
        }

        for (u32 row = 0; row + 1 < row_count; row++) {
            u32 height = pps->uniform_spacing_flag ? ((row + 1) * height_in_coding_tree_blocks) / row_count - (row * height_in_coding_tree_blocks) / row_count : pps->row_height_minus1[row] + 1;
            parameters.row_height_minus1[row] = (USHORT)(height - 1);
        }
    }

    parameters.diff_cu_qp_delta_depth = (UCHAR)pps->diff_cu_qp_delta_depth;
    parameters.pps_beta_offset_div2 = (CHAR)pps->pps_beta_offset_div2;
    parameters.pps_tc_offset_div2 = (CHAR)pps->pps_tc_offset_div2;
    parameters.log2_parallel_merge_level_minus2 = (UCHAR)pps->log2_parallel_merge_level_minus2;
    parameters.CurrPicOrderCntVal = order_count;

    // The hardware is given every picture still kept, then which of them this picture uses, by their place in that list
    u8 place_in_list[KRAFT_DECODER_MAX_SURFACES];
    u32 listed = 0;
    for (u32 index = 0; index < 15; index++) {
        parameters.RefPicList[index].bPicEntry = KRAFT_DECODER_NO_PICTURE;
    }

    MemSet(place_in_list, KRAFT_DECODER_NO_PICTURE, sizeof(place_in_list));
    for (u32 index = 0; index < decoder->surface_count && listed < 15; index++) {
        if (decoder->pictures[index].reference) {
            parameters.RefPicList[listed].bPicEntry = (UCHAR)index;
            parameters.PicOrderCntValList[listed] = decoder->pictures[index].picture_order_count;
            place_in_list[index] = (u8)listed;
            listed++;
        }
    }

    for (u32 index = 0; index < 8; index++) {
        parameters.RefPicSetStCurrBefore[index] = KRAFT_DECODER_NO_PICTURE;
        parameters.RefPicSetStCurrAfter[index] = KRAFT_DECODER_NO_PICTURE;
        parameters.RefPicSetLtCurr[index] = KRAFT_DECODER_NO_PICTURE;
        if (index < before_count) {
            u32 surface = DecoderFindPicture(decoder, before[index]);
            parameters.RefPicSetStCurrBefore[index] = place_in_list[surface == KRAFT_DECODER_NO_PICTURE ? stand_in : surface];
        }

        if (index < after_count) {
            u32 surface = DecoderFindPicture(decoder, after[index]);
            parameters.RefPicSetStCurrAfter[index] = place_in_list[surface == KRAFT_DECODER_NO_PICTURE ? stand_in : surface];
        }
    }

    parameters.StatusReportFeedbackNumber = ++decoder->report_number;

    // The driver answers "pending" while the surface is still busy with the frame before; it is asked again each
    // millisecond, up to 200 times
    HRESULT result = E_PENDING;
    for (u32 attempt = 0; attempt < 200 && (result == E_PENDING || result == DXGI_ERROR_WAS_STILL_DRAWING); attempt++) {
        result = decoder->video_context->DecoderBeginFrame(decoder->video_decoder, decoder->views[current], 0, nullptr);
        if (result == E_PENDING || result == DXGI_ERROR_WAS_STILL_DRAWING) {
            Platform::SleepMilliseconds(1);
        }
    }

    if (FAILED(result)) {
        KERROR("[decode] The decoder would not start a frame: 0x%08X", (unsigned)result);
        return false;
    }

    b32 submitted = DecoderFillBuffer(decoder, D3D11_VIDEO_DECODER_BUFFER_PICTURE_PARAMETERS, &parameters, sizeof(parameters));

    // The slices go in one after another, each behind a start code
    // The whole is padded to a multiple of 128 bytes, which the last slice is said to include
    DXVA_Slice_HEVC_Short slice_controls[KRAFT_DECODER_MAX_SLICES] = {};
    u32 bitstream_size = 0;
    if (submitted) {
        UINT capacity = 0;
        void* buffer = nullptr;
        result = decoder->video_context->GetDecoderBuffer(decoder->video_decoder, D3D11_VIDEO_DECODER_BUFFER_BITSTREAM, &capacity, &buffer);
        submitted = SUCCEEDED(result);
        if (submitted) {
            u8* bitstream = (u8*)buffer;
            for (u32 index = 0; index < slice_count && submitted; index++) {
                const HevcUnit* slice = slices[index];
                if ((u64)bitstream_size + 3 + slice->size > capacity) {
                    KERROR("[decode] a frame larger than the decoder's %u byte buffer", capacity);
                    submitted = false;

                    break;
                }

                slice_controls[index].BSNALunitDataLocation = bitstream_size;
                slice_controls[index].SliceBytesInBuffer = 3 + slice->size;
                bitstream[bitstream_size + 0] = 0;
                bitstream[bitstream_size + 1] = 0;
                bitstream[bitstream_size + 2] = 1;
                MemCpy(bitstream + bitstream_size + 3, slice->data, slice->size);
                bitstream_size += 3 + slice->size;
            }

            if (submitted) {
                u32 padded_size = (bitstream_size + 127) & ~127u;
                if (padded_size > capacity) {
                    padded_size = capacity;
                }

                MemSet(bitstream + bitstream_size, 0, padded_size - bitstream_size);
                slice_controls[slice_count - 1].SliceBytesInBuffer += padded_size - bitstream_size;
                bitstream_size = padded_size;
            }

            decoder->video_context->ReleaseDecoderBuffer(decoder->video_decoder, D3D11_VIDEO_DECODER_BUFFER_BITSTREAM);
        } else {
            KERROR("[decode] The decoder gave no buffer for the frame: 0x%08X", (unsigned)result);
        }
    }

    if (submitted) {
        submitted = DecoderFillBuffer(decoder, D3D11_VIDEO_DECODER_BUFFER_SLICE_CONTROL, slice_controls, slice_count * sizeof(DXVA_Slice_HEVC_Short));
    }

    if (submitted) {
        D3D11_VIDEO_DECODER_BUFFER_DESC buffers[3] = {};
        buffers[0].BufferType = D3D11_VIDEO_DECODER_BUFFER_PICTURE_PARAMETERS;
        buffers[0].DataSize = sizeof(parameters);
        buffers[1].BufferType = D3D11_VIDEO_DECODER_BUFFER_BITSTREAM;
        buffers[1].DataSize = bitstream_size;
        buffers[2].BufferType = D3D11_VIDEO_DECODER_BUFFER_SLICE_CONTROL;
        buffers[2].DataSize = slice_count * sizeof(DXVA_Slice_HEVC_Short);

        result = decoder->video_context->SubmitDecoderBuffers(decoder->video_decoder, 3, buffers);
        if (FAILED(result)) {
            KERROR("[decode] the decoder refused the frame: 0x%08X", (unsigned)result);
            submitted = false;
        }
    }

    result = decoder->video_context->DecoderEndFrame(decoder->video_decoder);
    if (!submitted || FAILED(result)) {
        if (submitted) {
            KERROR("[decode] the decoder could not finish the frame: 0x%08X", (unsigned)result);
        }

        return false;
    }

    decoder->pictures[current].reference = true;
    decoder->pictures[current].picture_order_count = order_count;
    decoder->decoded_any = true;

    // Only a picture that others in its layer may be predicted from moves the count's high bits along
    b32 leading_picture = first_slice->type >= 6 && first_slice->type <= 9;
    b32 nothing_predicted_from_it = first_slice->type <= 14 && (first_slice->type & 1) == 0;
    if (first_slice->temporal_id == 0 && !leading_picture && !nothing_predicted_from_it) {
        decoder->previous_order_count_lsb = order_count_lsb;
        decoder->previous_order_count_msb = order_count_msb;
    }

    out_picture->surfaces = decoder->surfaces;
    out_picture->slice = current;
    out_picture->crop_left = sps->crop_left;
    out_picture->crop_top = sps->crop_top;
    out_picture->width = sps->pic_width_in_luma_samples - sps->crop_left - sps->crop_right;
    out_picture->height = sps->pic_height_in_luma_samples - sps->crop_top - sps->crop_bottom;
    out_picture->ten_bit = decoder->ten_bit;
    out_picture->keyframe = keyframe;
    out_picture->picture_order_count = order_count;

    return true;
}

void VideoDecoderWaitForPicture(VideoDecoder* decoder, const VideoPicture* picture) {
    // Reading a corner of the picture back is what makes the driver finish decoding it
    // An event query on the device answers once the frame is handed to the video engine, which is before the picture exists
    if (!decoder->wait_staging) {
        D3D11_TEXTURE2D_DESC description = {};
        description.Width = 64;
        description.Height = 64;
        description.MipLevels = 1;
        description.ArraySize = 1;
        description.Format = decoder->format;
        description.SampleDesc.Count = 1;
        description.Usage = D3D11_USAGE_STAGING;
        description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(decoder->device->CreateTexture2D(&description, nullptr, &decoder->wait_staging))) {
            return;
        }
    }

    D3D11_BOX corner = {0, 0, 0, 64, 64, 1};
    decoder->context->CopySubresourceRegion(decoder->wait_staging, 0, 0, 0, 0, picture->surfaces, picture->slice, &corner);
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (SUCCEEDED(decoder->context->Map(decoder->wait_staging, 0, D3D11_MAP_READ, 0, &mapped))) {
        decoder->context->Unmap(decoder->wait_staging, 0);
    }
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

    if (!decoder->staging) {
        D3D11_TEXTURE2D_DESC description = {};
        description.Width = decoder->surface_width;
        description.Height = decoder->surface_height;
        description.MipLevels = 1;
        description.ArraySize = 1;
        description.Format = decoder->format;
        description.SampleDesc.Count = 1;
        description.Usage = D3D11_USAGE_STAGING;
        description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        HRESULT result = decoder->device->CreateTexture2D(&description, nullptr, &decoder->staging);
        if (FAILED(result)) {
            KERROR("[decode] no texture to read a picture back through: 0x%08X", (unsigned)result);
            return 0;
        }
    }

    decoder->context->CopySubresourceRegion(decoder->staging, 0, 0, 0, 0, picture->surfaces, picture->slice, nullptr);

    D3D11_MAPPED_SUBRESOURCE mapped = {};
    HRESULT result = decoder->context->Map(decoder->staging, 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(result)) {
        KERROR("[decode] a decoded picture cannot be read back: 0x%08X", (unsigned)result);
        return 0;
    }

    // The surface holds the luma rows, then rows of interleaved chroma pairs; P010 keeps its 10 bits at the top of 16
    const u8* luma_rows = (const u8*)mapped.pData;
    const u8* chroma_rows = luma_rows + (u64)mapped.RowPitch * decoder->surface_height;
    u8* luma_out = out;
    u8* first_chroma_out = out + luma_bytes;
    u8* second_chroma_out = first_chroma_out + chroma_bytes;
    for (u32 y = 0; y < picture->height; y++) {
        const u8* row = luma_rows + (u64)(y + picture->crop_top) * mapped.RowPitch + (u64)picture->crop_left * bytes_per_sample;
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
        const u8* row = chroma_rows + (u64)(y + picture->crop_top / 2) * mapped.RowPitch + (u64)(picture->crop_left / 2) * 2 * bytes_per_sample;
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

    decoder->context->Unmap(decoder->staging, 0);
    return total_bytes;
}

void VideoDecoderClose(VideoDecoder* decoder) {
    if (!decoder) {
        return;
    }

    DecoderReleaseSurfaces(decoder);
    KRAFT_MEDIA_RELEASE(decoder->video_context);
    KRAFT_MEDIA_RELEASE(decoder->video_device);
}

} // namespace kraft
