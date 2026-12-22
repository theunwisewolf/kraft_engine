#include <media/kraft_hevc.h>

namespace kraft {

struct HevcBits {
    const u8* data;
    u64 bit_count;
    u64 position;

    // A read went past the end: every read after it gives 0, and the caller checks this once at the end
    b32 overrun;
};

static u32 HevcReadBits(HevcBits* bits, u32 count) {
    u32 value = 0;
    for (u32 index = 0; index < count; index++) {
        if (bits->position >= bits->bit_count) {
            bits->overrun = true;
            return 0;
        }
        u32 bit = (bits->data[bits->position >> 3] >> (7 - (bits->position & 7))) & 1;
        value = (value << 1) | bit;
        bits->position++;
    }

    return value;
}

static void HevcSkipBits(HevcBits* bits, u64 count) {
    if (bits->position + count > bits->bit_count) {
        bits->overrun = true;
        bits->position = bits->bit_count;
        return;
    }

    bits->position += count;
}

// An unsigned Exp-Golomb number, ue(v) in the standard
static u32 HevcReadUnsigned(HevcBits* bits) {
    u32 zeros = 0;
    for (;;) {
        u32 bit = HevcReadBits(bits, 1);
        if (bits->overrun) {
            return 0;
        }
        if (bit) {
            break;
        }
        if (++zeros > 31) {
            bits->overrun = true;
            return 0;
        }
    }

    if (zeros == 0) {
        return 0;
    }

    return ((1u << zeros) - 1) + HevcReadBits(bits, zeros);
}

// A signed Exp-Golomb number, se(v) in the standard
static i32 HevcReadSigned(HevcBits* bits) {
    u32 code = HevcReadUnsigned(bits);
    return (code & 1) ? (i32)((code + 1) >> 1) : -(i32)(code >> 1);
}

// Copies a unit's payload without the 0x03 bytes an encoder puts after two zeros, so that no payload looks like
// a start code. Returns how many bytes were written.
static u32 HevcRemoveEmulationPrevention(const u8* in, u32 size, u8* out, u32 capacity) {
    u32 written = 0;
    u32 zeros = 0;
    for (u32 index = 0; index < size && written < capacity; index++) {
        u8 byte = in[index];
        if (zeros >= 2 && byte == 3) {
            zeros = 0;
            continue;
        }

        zeros = byte == 0 ? zeros + 1 : 0;
        out[written++] = byte;
    }

    return written;
}

// The smallest number of bits that tells `count` values apart
static u32 HevcBitsFor(u32 count) {
    u32 bits = 0;
    while ((1u << bits) < count) {
        bits++;
    }

    return bits;
}

u32 HevcSplitUnits(const u8* data, u32 size, HevcUnit* units, u32 capacity) {
    u32 count = 0;
    u32 index = 0;
    u32 unit_start = 0;
    b32 in_unit = false;
    while (index <= size) {
        b32 at_end = index == size;
        b32 at_start_code = !at_end && index + 2 < size && data[index] == 0 && data[index + 1] == 0 && data[index + 2] == 1;
        if (!at_end && !at_start_code) {
            index++;
            continue;
        }

        if (in_unit) {
            u32 unit_end = index;
            while (unit_end > unit_start && data[unit_end - 1] == 0) {
                unit_end--;
            }

            if (unit_end - unit_start >= 2 && count < capacity) {
                HevcUnit* unit = &units[count++];
                unit->data = data + unit_start;
                unit->size = unit_end - unit_start;
                unit->type = (unit->data[0] >> 1) & 0x3F;
                unit->temporal_id = (unit->data[1] & 7) ? (unit->data[1] & 7) - 1 : 0;
            }
        }

        if (at_end) {
            break;
        }

        unit_start = index + 3;
        in_unit = true;
        index += 3;
    }

    return count;
}

b32 HevcIsSlice(u32 unit_type) {
    return unit_type <= HEVC_UNIT_RASL_R || (unit_type >= HEVC_UNIT_BLA_W_LP && unit_type <= HEVC_UNIT_CRA);
}

b32 HevcIsKeyframe(u32 unit_type) {
    return unit_type >= HEVC_UNIT_BLA_W_LP && unit_type <= HEVC_UNIT_LAST_KEYFRAME_KIND;
}

static b32 HevcAddToSet(i32* deltas, u8* used_flags, u32* count, i32 delta, u8 used) {
    if (*count >= KRAFT_HEVC_MAX_REFERENCES) {
        return false;
    }

    deltas[*count] = delta;
    used_flags[*count] = used;
    (*count)++;

    return true;
}

// st_ref_pic_set() in the standard
// `index` is the set's place in the sequence's list, or the length of that list for a set a slice header carries itself
static b32 HevcParseShortTermSet(HevcBits* bits, const HevcSps* sps, u32 index, b32 in_slice_header, HevcShortTermSet* out, u32* out_predicted_from_set_size) {
    MemZero(out, sizeof(*out));
    if (out_predicted_from_set_size) {
        *out_predicted_from_set_size = 0;
    }

    u32 predicted = index != 0 ? HevcReadBits(bits, 1) : 0;
    if (!predicted) {
        u32 negative_count = HevcReadUnsigned(bits);
        u32 positive_count = HevcReadUnsigned(bits);
        if (negative_count > KRAFT_HEVC_MAX_REFERENCES || positive_count > KRAFT_HEVC_MAX_REFERENCES) {
            return false;
        }

        i32 delta = 0;
        for (u32 entry = 0; entry < negative_count; entry++) {
            delta -= (i32)HevcReadUnsigned(bits) + 1;
            out->negative_delta[entry] = delta;
            out->negative_used[entry] = (u8)HevcReadBits(bits, 1);
        }

        delta = 0;
        for (u32 entry = 0; entry < positive_count; entry++) {
            delta += (i32)HevcReadUnsigned(bits) + 1;
            out->positive_delta[entry] = delta;
            out->positive_used[entry] = (u8)HevcReadBits(bits, 1);
        }

        out->negative_count = negative_count;
        out->positive_count = positive_count;
        return !bits->overrun;
    }

    u32 steps_back = 1;
    if (in_slice_header) {
        steps_back = HevcReadUnsigned(bits) + 1;
    }

    if (steps_back > index) {
        return false;
    }

    const HevcShortTermSet* reference = &sps->short_term_sets[index - steps_back];
    u32 delta_sign = HevcReadBits(bits, 1);
    i32 delta_magnitude = (i32)HevcReadUnsigned(bits) + 1;
    i32 delta = delta_sign ? -delta_magnitude : delta_magnitude;

    u32 reference_count = reference->negative_count + reference->positive_count;
    u8 used[2 * KRAFT_HEVC_MAX_REFERENCES + 1];
    u8 kept[2 * KRAFT_HEVC_MAX_REFERENCES + 1];
    for (u32 entry = 0; entry <= reference_count; entry++) {
        used[entry] = (u8)HevcReadBits(bits, 1);
        kept[entry] = used[entry] ? 1 : (u8)HevcReadBits(bits, 1);
    }

    if (out_predicted_from_set_size) {
        *out_predicted_from_set_size = reference_count;
    }

    // Equations 7-61 and 7-62: every entry of the reference set, and the reference picture itself, moved by `delta`
    // and sorted by which side of the current picture it lands on
    b32 fits = true;
    for (i32 entry = (i32)reference->positive_count - 1; entry >= 0; entry--) {
        i32 moved = reference->positive_delta[entry] + delta;
        u32 flag = reference->negative_count + (u32)entry;
        if (moved < 0 && kept[flag]) {
            fits = fits && HevcAddToSet(out->negative_delta, out->negative_used, &out->negative_count, moved, used[flag]);
        }
    }

    if (delta < 0 && kept[reference_count]) {
        fits = fits && HevcAddToSet(out->negative_delta, out->negative_used, &out->negative_count, delta, used[reference_count]);
    }

    for (u32 entry = 0; entry < reference->negative_count; entry++) {
        i32 moved = reference->negative_delta[entry] + delta;
        if (moved < 0 && kept[entry]) {
            fits = fits && HevcAddToSet(out->negative_delta, out->negative_used, &out->negative_count, moved, used[entry]);
        }
    }

    for (i32 entry = (i32)reference->negative_count - 1; entry >= 0; entry--) {
        i32 moved = reference->negative_delta[entry] + delta;
        if (moved > 0 && kept[entry]) {
            fits = fits && HevcAddToSet(out->positive_delta, out->positive_used, &out->positive_count, moved, used[entry]);
        }
    }

    if (delta > 0 && kept[reference_count]) {
        fits = fits && HevcAddToSet(out->positive_delta, out->positive_used, &out->positive_count, delta, used[reference_count]);
    }

    for (u32 entry = 0; entry < reference->positive_count; entry++) {
        i32 moved = reference->positive_delta[entry] + delta;
        u32 flag = reference->negative_count + entry;
        if (moved > 0 && kept[flag]) {
            fits = fits && HevcAddToSet(out->positive_delta, out->positive_used, &out->positive_count, moved, used[flag]);
        }
    }

    return fits && !bits->overrun;
}

// profile_tier_level() in the standard, none of which a hardware decoder is told
static void HevcSkipProfileTierLevel(HevcBits* bits, u32 max_sub_layers_minus1) {
    HevcSkipBits(bits, 96);
    u32 profile_present[8] = {};
    u32 level_present[8] = {};
    for (u32 layer = 0; layer < max_sub_layers_minus1; layer++) {
        profile_present[layer] = HevcReadBits(bits, 1);
        level_present[layer] = HevcReadBits(bits, 1);
    }

    if (max_sub_layers_minus1 > 0) {
        HevcSkipBits(bits, 2 * (8 - max_sub_layers_minus1));
    }

    for (u32 layer = 0; layer < max_sub_layers_minus1; layer++) {
        if (profile_present[layer]) {
            HevcSkipBits(bits, 88);
        }

        if (level_present[layer]) {
            HevcSkipBits(bits, 8);
        }
    }
}

b32 HevcParseSps(HevcParser* parser, const HevcUnit* unit) {
    u8 payload[4096];
    u32 payload_size = HevcRemoveEmulationPrevention(unit->data + 2, unit->size - 2, payload, sizeof(payload));
    HevcBits bits = {payload, (u64)payload_size * 8, 0, false};

    HevcSkipBits(&bits, 4);
    u32 max_sub_layers_minus1 = HevcReadBits(&bits, 3);
    HevcSkipBits(&bits, 1);
    HevcSkipProfileTierLevel(&bits, max_sub_layers_minus1);

    u32 id = HevcReadUnsigned(&bits);
    if (bits.overrun || id >= KRAFT_HEVC_MAX_SPS) {
        KERROR("[hevc] a sequence parameter set that cannot be read");
        return false;
    }

    HevcSps* sps = &parser->sps[id];
    MemZero(sps, sizeof(*sps));

    sps->chroma_format_idc = HevcReadUnsigned(&bits);
    if (sps->chroma_format_idc == 3) {
        sps->separate_colour_plane_flag = HevcReadBits(&bits, 1);
    }

    sps->pic_width_in_luma_samples = HevcReadUnsigned(&bits);
    sps->pic_height_in_luma_samples = HevcReadUnsigned(&bits);
    if (HevcReadBits(&bits, 1)) {
        u32 horizontal_unit = (sps->chroma_format_idc == 1 || sps->chroma_format_idc == 2) ? 2 : 1;
        u32 vertical_unit = sps->chroma_format_idc == 1 ? 2 : 1;
        sps->crop_left = HevcReadUnsigned(&bits) * horizontal_unit;
        sps->crop_right = HevcReadUnsigned(&bits) * horizontal_unit;
        sps->crop_top = HevcReadUnsigned(&bits) * vertical_unit;
        sps->crop_bottom = HevcReadUnsigned(&bits) * vertical_unit;
    }

    sps->bit_depth_luma_minus8 = HevcReadUnsigned(&bits);
    sps->bit_depth_chroma_minus8 = HevcReadUnsigned(&bits);
    sps->log2_max_pic_order_cnt_lsb_minus4 = HevcReadUnsigned(&bits);

    u32 every_sub_layer = HevcReadBits(&bits, 1);
    for (u32 layer = every_sub_layer ? 0 : max_sub_layers_minus1; layer <= max_sub_layers_minus1; layer++) {
        sps->sps_max_dec_pic_buffering_minus1 = HevcReadUnsigned(&bits);
        sps->sps_max_num_reorder_pics = HevcReadUnsigned(&bits);
        HevcReadUnsigned(&bits);
    }

    sps->log2_min_luma_coding_block_size_minus3 = HevcReadUnsigned(&bits);
    sps->log2_diff_max_min_luma_coding_block_size = HevcReadUnsigned(&bits);
    sps->log2_min_luma_transform_block_size_minus2 = HevcReadUnsigned(&bits);
    sps->log2_diff_max_min_luma_transform_block_size = HevcReadUnsigned(&bits);
    sps->max_transform_hierarchy_depth_inter = HevcReadUnsigned(&bits);
    sps->max_transform_hierarchy_depth_intra = HevcReadUnsigned(&bits);

    sps->scaling_list_enabled_flag = HevcReadBits(&bits, 1);
    if (sps->scaling_list_enabled_flag) {
        KERROR("[hevc] the stream uses scaling lists, which this parser does not read");
        return false;
    }

    sps->amp_enabled_flag = HevcReadBits(&bits, 1);
    sps->sample_adaptive_offset_enabled_flag = HevcReadBits(&bits, 1);
    sps->pcm_enabled_flag = HevcReadBits(&bits, 1);
    if (sps->pcm_enabled_flag) {
        sps->pcm_sample_bit_depth_luma_minus1 = HevcReadBits(&bits, 4);
        sps->pcm_sample_bit_depth_chroma_minus1 = HevcReadBits(&bits, 4);
        sps->log2_min_pcm_luma_coding_block_size_minus3 = HevcReadUnsigned(&bits);
        sps->log2_diff_max_min_pcm_luma_coding_block_size = HevcReadUnsigned(&bits);
        sps->pcm_loop_filter_disabled_flag = HevcReadBits(&bits, 1);
    }

    sps->num_short_term_ref_pic_sets = HevcReadUnsigned(&bits);
    if (bits.overrun || sps->num_short_term_ref_pic_sets > 64) {
        KERROR("[hevc] a sequence parameter set that cannot be read");
        return false;
    }

    for (u32 index = 0; index < sps->num_short_term_ref_pic_sets; index++) {
        if (!HevcParseShortTermSet(&bits, sps, index, false, &sps->short_term_sets[index], nullptr)) {
            KERROR("[hevc] a reference picture set that cannot be read");
            return false;
        }
    }

    sps->long_term_ref_pics_present_flag = HevcReadBits(&bits, 1);
    if (sps->long_term_ref_pics_present_flag) {
        sps->num_long_term_ref_pics_sps = HevcReadUnsigned(&bits);
        if (sps->num_long_term_ref_pics_sps > 32) {
            return false;
        }
        for (u32 index = 0; index < sps->num_long_term_ref_pics_sps; index++) {
            HevcSkipBits(&bits, sps->log2_max_pic_order_cnt_lsb_minus4 + 4 + 1);
        }
    }

    sps->sps_temporal_mvp_enabled_flag = HevcReadBits(&bits, 1);
    sps->strong_intra_smoothing_enabled_flag = HevcReadBits(&bits, 1);

    if (bits.overrun || sps->chroma_format_idc != 1 || sps->bit_depth_luma_minus8 != sps->bit_depth_chroma_minus8 || sps->pic_width_in_luma_samples == 0 || sps->pic_height_in_luma_samples == 0 ||
        sps->log2_max_pic_order_cnt_lsb_minus4 > 12) {
        KERROR("[hevc] a sequence parameter set this parser does not read: it reads 4:2:0 with one bit depth");
        return false;
    }

    sps->valid = true;
    return true;
}

b32 HevcParsePps(HevcParser* parser, const HevcUnit* unit) {
    u8 payload[1024];
    u32 payload_size = HevcRemoveEmulationPrevention(unit->data + 2, unit->size - 2, payload, sizeof(payload));
    HevcBits bits = {payload, (u64)payload_size * 8, 0, false};

    u32 id = HevcReadUnsigned(&bits);
    if (bits.overrun || id >= KRAFT_HEVC_MAX_PPS) {
        KERROR("[hevc] a picture parameter set that cannot be read");
        return false;
    }
    HevcPps* pps = &parser->pps[id];
    MemZero(pps, sizeof(*pps));

    pps->sps_id = HevcReadUnsigned(&bits);
    pps->dependent_slice_segments_enabled_flag = HevcReadBits(&bits, 1);
    pps->output_flag_present_flag = HevcReadBits(&bits, 1);
    pps->num_extra_slice_header_bits = HevcReadBits(&bits, 3);
    pps->sign_data_hiding_enabled_flag = HevcReadBits(&bits, 1);
    pps->cabac_init_present_flag = HevcReadBits(&bits, 1);
    pps->num_ref_idx_l0_default_active_minus1 = HevcReadUnsigned(&bits);
    pps->num_ref_idx_l1_default_active_minus1 = HevcReadUnsigned(&bits);
    pps->init_qp_minus26 = HevcReadSigned(&bits);
    pps->constrained_intra_pred_flag = HevcReadBits(&bits, 1);
    pps->transform_skip_enabled_flag = HevcReadBits(&bits, 1);
    pps->cu_qp_delta_enabled_flag = HevcReadBits(&bits, 1);
    if (pps->cu_qp_delta_enabled_flag) {
        pps->diff_cu_qp_delta_depth = HevcReadUnsigned(&bits);
    }
    pps->pps_cb_qp_offset = HevcReadSigned(&bits);
    pps->pps_cr_qp_offset = HevcReadSigned(&bits);
    pps->pps_slice_chroma_qp_offsets_present_flag = HevcReadBits(&bits, 1);
    pps->weighted_pred_flag = HevcReadBits(&bits, 1);
    pps->weighted_bipred_flag = HevcReadBits(&bits, 1);
    pps->transquant_bypass_enabled_flag = HevcReadBits(&bits, 1);
    pps->tiles_enabled_flag = HevcReadBits(&bits, 1);
    pps->entropy_coding_sync_enabled_flag = HevcReadBits(&bits, 1);
    pps->uniform_spacing_flag = 1;
    if (pps->tiles_enabled_flag) {
        pps->num_tile_columns_minus1 = HevcReadUnsigned(&bits);
        pps->num_tile_rows_minus1 = HevcReadUnsigned(&bits);
        if (bits.overrun || pps->num_tile_columns_minus1 >= 20 || pps->num_tile_rows_minus1 >= 22) {
            KERROR("[hevc] a picture parameter set with more tiles than the standard allows");
            return false;
        }

        pps->uniform_spacing_flag = HevcReadBits(&bits, 1);
        if (!pps->uniform_spacing_flag) {
            for (u32 column = 0; column < pps->num_tile_columns_minus1; column++) {
                pps->column_width_minus1[column] = HevcReadUnsigned(&bits);
            }

            for (u32 row = 0; row < pps->num_tile_rows_minus1; row++) {
                pps->row_height_minus1[row] = HevcReadUnsigned(&bits);
            }
        }

        pps->loop_filter_across_tiles_enabled_flag = HevcReadBits(&bits, 1);
    }

    pps->pps_loop_filter_across_slices_enabled_flag = HevcReadBits(&bits, 1);
    if (HevcReadBits(&bits, 1)) {
        pps->deblocking_filter_override_enabled_flag = HevcReadBits(&bits, 1);
        pps->pps_deblocking_filter_disabled_flag = HevcReadBits(&bits, 1);
        if (!pps->pps_deblocking_filter_disabled_flag) {
            pps->pps_beta_offset_div2 = HevcReadSigned(&bits);
            pps->pps_tc_offset_div2 = HevcReadSigned(&bits);
        }
    }

    if (HevcReadBits(&bits, 1)) {
        KERROR("[hevc] the stream uses scaling lists, which this parser does not read");
        return false;
    }

    pps->lists_modification_present_flag = HevcReadBits(&bits, 1);
    pps->log2_parallel_merge_level_minus2 = HevcReadUnsigned(&bits);
    pps->slice_segment_header_extension_present_flag = HevcReadBits(&bits, 1);

    if (bits.overrun || pps->sps_id >= KRAFT_HEVC_MAX_SPS) {
        KERROR("[hevc] a picture parameter set that cannot be read");
        return false;
    }

    pps->valid = true;
    return true;
}

b32 HevcParseSliceHeader(const HevcParser* parser, const HevcUnit* unit, HevcSliceHeader* out_header) {
    MemZero(out_header, sizeof(*out_header));

    // A slice header is a few dozen bytes; the rest of the unit is the picture
    u8 payload[512];
    u32 payload_size = HevcRemoveEmulationPrevention(unit->data + 2, unit->size - 2, payload, sizeof(payload));
    HevcBits bits = {payload, (u64)payload_size * 8, 0, false};

    out_header->first_slice_segment_in_pic_flag = HevcReadBits(&bits, 1);
    if (HevcIsKeyframe(unit->type)) {
        HevcSkipBits(&bits, 1);
    }

    out_header->pps_id = HevcReadUnsigned(&bits);
    if (bits.overrun || out_header->pps_id >= KRAFT_HEVC_MAX_PPS || !parser->pps[out_header->pps_id].valid) {
        KERROR("[hevc] a slice names a picture parameter set that has not arrived");
        return false;
    }

    const HevcPps* pps = &parser->pps[out_header->pps_id];
    const HevcSps* sps = &parser->sps[pps->sps_id];
    if (!sps->valid) {
        KERROR("[hevc] A slice names a sequence parameter set that has not arrived");
        return false;
    }

    if (!out_header->first_slice_segment_in_pic_flag) {
        return true;
    }

    HevcSkipBits(&bits, pps->num_extra_slice_header_bits);
    out_header->slice_type = HevcReadUnsigned(&bits);
    if (pps->output_flag_present_flag) {
        HevcSkipBits(&bits, 1);
    }

    if (sps->separate_colour_plane_flag) {
        HevcSkipBits(&bits, 2);
    }

    if (unit->type != HEVC_UNIT_IDR_W_RADL && unit->type != HEVC_UNIT_IDR_N_LP) {
        out_header->slice_pic_order_cnt_lsb = HevcReadBits(&bits, sps->log2_max_pic_order_cnt_lsb_minus4 + 4);
        u32 set_from_sequence = HevcReadBits(&bits, 1);
        if (!set_from_sequence) {
            u64 began = bits.position;
            if (!HevcParseShortTermSet(&bits, sps, sps->num_short_term_ref_pic_sets, true, &out_header->short_term_set, &out_header->predicted_from_set_size)) {
                KERROR("[hevc] a slice's reference picture set cannot be read");
                return false;
            }
            out_header->short_term_set_bits = (u32)(bits.position - began);
        } else {
            u32 set_index = 0;
            if (sps->num_short_term_ref_pic_sets > 1) {
                set_index = HevcReadBits(&bits, HevcBitsFor(sps->num_short_term_ref_pic_sets));
            }

            if (set_index >= sps->num_short_term_ref_pic_sets) {
                KERROR("[hevc] a slice names a reference picture set the sequence does not have");
                return false;
            }

            out_header->short_term_set = sps->short_term_sets[set_index];
        }

        if (sps->long_term_ref_pics_present_flag) {
            u32 from_sequence = sps->num_long_term_ref_pics_sps > 0 ? HevcReadUnsigned(&bits) : 0;
            u32 own = HevcReadUnsigned(&bits);
            if (from_sequence + own > 0) {
                KERROR("[hevc] The stream uses long-term reference pictures, which this parser does not keep");
                return false;
            }
        }
    }

    if (bits.overrun) {
        KERROR("[hevc] Slice header cannot be read");
        return false;
    }

    return true;
}

} // namespace kraft
