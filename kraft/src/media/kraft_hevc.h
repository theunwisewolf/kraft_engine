#pragma once

#include <media/kraft_media_base.h>

namespace kraft {

#define KRAFT_HEVC_MAX_SPS 16
#define KRAFT_HEVC_MAX_PPS 64
#define KRAFT_HEVC_MAX_SHORT_TERM_SETS 65
#define KRAFT_HEVC_MAX_REFERENCES 16

enum HevcUnitType {
    HEVC_UNIT_RASL_R = 9,
    HEVC_UNIT_BLA_W_LP = 16,
    HEVC_UNIT_IDR_W_RADL = 19,
    HEVC_UNIT_IDR_N_LP = 20,
    HEVC_UNIT_CRA = 21,
    HEVC_UNIT_LAST_KEYFRAME_KIND = 23,
    HEVC_UNIT_VPS = 32,
    HEVC_UNIT_SPS = 33,
    HEVC_UNIT_PPS = 34,
};

// One NAL unit of a stream, without its start code
struct HevcUnit {
    const u8* data;
    u32 size;
    u32 type;
    u32 temporal_id;
};

struct HevcShortTermSet {
    u32 negative_count;
    u32 positive_count;
    i32 negative_delta[KRAFT_HEVC_MAX_REFERENCES];
    u8 negative_used[KRAFT_HEVC_MAX_REFERENCES];
    i32 positive_delta[KRAFT_HEVC_MAX_REFERENCES];
    u8 positive_used[KRAFT_HEVC_MAX_REFERENCES];
};

struct HevcSps {
    b32 valid;
    u32 chroma_format_idc;
    u32 separate_colour_plane_flag;
    u32 pic_width_in_luma_samples;
    u32 pic_height_in_luma_samples;

    // What to cut from each edge of a decoded picture, in luma samples
    u32 crop_left;
    u32 crop_right;
    u32 crop_top;
    u32 crop_bottom;

    u32 bit_depth_luma_minus8;
    u32 bit_depth_chroma_minus8;
    u32 log2_max_pic_order_cnt_lsb_minus4;
    u32 sps_max_dec_pic_buffering_minus1;
    u32 sps_max_num_reorder_pics;
    u32 log2_min_luma_coding_block_size_minus3;
    u32 log2_diff_max_min_luma_coding_block_size;
    u32 log2_min_luma_transform_block_size_minus2;
    u32 log2_diff_max_min_luma_transform_block_size;
    u32 max_transform_hierarchy_depth_inter;
    u32 max_transform_hierarchy_depth_intra;
    u32 scaling_list_enabled_flag;
    u32 amp_enabled_flag;
    u32 sample_adaptive_offset_enabled_flag;
    u32 pcm_enabled_flag;
    u32 pcm_sample_bit_depth_luma_minus1;
    u32 pcm_sample_bit_depth_chroma_minus1;
    u32 log2_min_pcm_luma_coding_block_size_minus3;
    u32 log2_diff_max_min_pcm_luma_coding_block_size;
    u32 pcm_loop_filter_disabled_flag;
    u32 num_short_term_ref_pic_sets;
    HevcShortTermSet short_term_sets[KRAFT_HEVC_MAX_SHORT_TERM_SETS];
    u32 long_term_ref_pics_present_flag;
    u32 num_long_term_ref_pics_sps;
    u32 sps_temporal_mvp_enabled_flag;
    u32 strong_intra_smoothing_enabled_flag;
};

// A picture parameter set
struct HevcPps {
    b32 valid;
    u32 sps_id;
    u32 dependent_slice_segments_enabled_flag;
    u32 output_flag_present_flag;
    u32 num_extra_slice_header_bits;
    u32 sign_data_hiding_enabled_flag;
    u32 cabac_init_present_flag;
    u32 num_ref_idx_l0_default_active_minus1;
    u32 num_ref_idx_l1_default_active_minus1;
    i32 init_qp_minus26;
    u32 constrained_intra_pred_flag;
    u32 transform_skip_enabled_flag;
    u32 cu_qp_delta_enabled_flag;
    u32 diff_cu_qp_delta_depth;
    i32 pps_cb_qp_offset;
    i32 pps_cr_qp_offset;
    u32 pps_slice_chroma_qp_offsets_present_flag;
    u32 weighted_pred_flag;
    u32 weighted_bipred_flag;
    u32 transquant_bypass_enabled_flag;
    u32 tiles_enabled_flag;
    u32 entropy_coding_sync_enabled_flag;
    u32 num_tile_columns_minus1;
    u32 num_tile_rows_minus1;
    u32 uniform_spacing_flag;
    u32 column_width_minus1[19];
    u32 row_height_minus1[21];
    u32 loop_filter_across_tiles_enabled_flag;
    u32 pps_loop_filter_across_slices_enabled_flag;
    u32 deblocking_filter_override_enabled_flag;
    u32 pps_deblocking_filter_disabled_flag;
    i32 pps_beta_offset_div2;
    i32 pps_tc_offset_div2;
    u32 lists_modification_present_flag;
    u32 log2_parallel_merge_level_minus2;
    u32 slice_segment_header_extension_present_flag;
};

// The start of a slice header: as far as a hardware decoder needs it read
struct HevcSliceHeader {
    // Only the first slice segment of a picture is read past its parameter set
    b32 first_slice_segment_in_pic_flag;
    u32 pps_id;
    u32 slice_type;
    u32 slice_pic_order_cnt_lsb;
    HevcShortTermSet short_term_set;

    // How many bits the header spent on a set of its own; 0 when it names one of the sequence's
    u32 short_term_set_bits;

    // How many pictures the set that one was predicted from holds; 0 when it was not predicted
    u32 predicted_from_set_size;
};

struct HevcParser {
    HevcSps sps[KRAFT_HEVC_MAX_SPS];
    HevcPps pps[KRAFT_HEVC_MAX_PPS];
};

// Splits a stream that marks its units with start codes (Annex B)
// Returns how many units were written to `units`
u32 HevcSplitUnits(const u8* data, u32 size, HevcUnit* units, u32 capacity);

b32 HevcIsSlice(u32 unit_type);
b32 HevcIsKeyframe(u32 unit_type);

b32 HevcParseSps(HevcParser* parser, const HevcUnit* unit);
b32 HevcParsePps(HevcParser* parser, const HevcUnit* unit);

// The parameter sets the slice names have to have been parsed already
b32 HevcParseSliceHeader(const HevcParser* parser, const HevcUnit* unit, HevcSliceHeader* out_header);

} // namespace kraft
