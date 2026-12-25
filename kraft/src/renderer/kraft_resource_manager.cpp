#pragma once

#include "kraft_resource_manager.h"

#include <containers/kraft_array.h>

#include <core/kraft_core_includes.h>
#include <renderer/kraft_graphics_device.h>
#include <renderer/kraft_renderer_types.h>
#include <renderer/kraft_resource_pool.inl>

namespace kraft::r {

struct ResourceManager* ResourceManager = nullptr;

static PhysicalDeviceFormatSpecs g_format_specs;

void ResourceManager::SetPhysicalDeviceFormatSpecs(const PhysicalDeviceFormatSpecs& specifications) {
    g_format_specs = specifications;
}

const PhysicalDeviceFormatSpecs& ResourceManager::GetPhysicalDeviceFormatSpecs() const {
    return g_format_specs;
}

BufferView ResourceManager::CreateTempBuffer(u64 size) {
    return this->AllocateFrameMemory(size, 128, BUFFER_USAGE_FLAGS_TRANSFER_SRC | BUFFER_USAGE_FLAGS_TRANSFER_DST);
}

//
// Shared by every graphics API's ResourceManager
//

[[maybe_unused]] static Texture TextureMetadataFor(const TextureDescription& description) {
    Texture metadata = {
        .width = description.dimensions.x,
        .height = description.dimensions.y,
        .channels = (u8)description.dimensions.w,
        .format = description.format,
        .sample_count = description.sample_count,
        .usage = description.usage,
    };

    StringCopyToBuffer(String8FromCString(description.debug_name), metadata.debug_name, sizeof(metadata.debug_name));

    return metadata;
}

// Compares two samplers field by field
// MemCmp would also compare the padding after anisotropy_enabled, which can be anything
static bool SamplersMatch(const TextureSamplerDescription& a, const TextureSamplerDescription& b) {
    return a.min_filter == b.min_filter && a.mag_filter == b.mag_filter && a.wrap_mode_u == b.wrap_mode_u && a.wrap_mode_v == b.wrap_mode_v && a.wrap_mode_w == b.wrap_mode_w &&
           a.mip_map_mode == b.mip_map_mode && a.compare == b.compare && a.anisotropy_enabled == b.anisotropy_enabled;
}

// Finds a sampler that was already made from an equal description
// They can be shared because samplers are never destroyed
template <typename T> static Handle<TextureSampler> FindTextureSampler(const Pool<T, TextureSampler>* pool, const TextureSamplerDescription& description) {
    for (u64 i = 0; i < pool->GetCapacity(); i++) {
        if (pool->InUse(i) && SamplersMatch(pool->auxiliary_data[i].description, description)) {
            return pool->handles[i];
        }
    }

    return Handle<TextureSampler>::Invalid();
}

// Checks that a pipeline only needs what Direct3D 11 and Metal support here so far
// Returns false and logs the reason if it needs more
[[maybe_unused]] static bool PipelineIsPortable(const PipelineDescription& description) {
    const char* unsupported = nullptr;
    unsupported = description.depth_format != Format::Count || description.depth_test != CompareOp::Never || description.depth_write ? "depth" : unsupported;
    unsupported = description.sample_count > 1 ? "several samples per pixel" : unsupported;
    unsupported = description.polygon_mode == PolygonMode::Point ? "points" : unsupported;
    unsupported = description.line_width != 1.0f ? "a line width" : unsupported;
    unsupported = description.set_count > 1 ? "more than one set of bindings" : unsupported;
    unsupported = description.push_constant_size > KRAFT_GRAPHICS_MAX_CONSTANTS_SIZE ? "that many push constants" : unsupported;
    if (unsupported) {
        KERROR("[PipelineIsPortable]: %s draws with %s, which only Vulkan pipelines can here", description.debug_name ? description.debug_name : "A pipeline", unsupported);
        return false;
    }

    return true;
}

// Works out the area ReadTextureData reads: the whole texture when `description` doesn't give one
// Returns false if the texture's handle isn't valid or OutBuffer is too small
template <typename T>
static bool TextureAreaToRead(const Pool<T, Texture>* pool, const ReadTextureDataDescription& description, u32* out_width, u32* out_height, u32* out_row_size) {
    const Texture* texture = pool->GetAuxiliaryData(description.SrcTexture);
    if (!texture) {
        KERROR("[TextureAreaToRead]: The texture handle isn't valid");
        return false;
    }

    *out_width = description.Width == 0 ? (u32)texture->width : description.Width;
    *out_height = description.Height == 0 ? (u32)texture->height : description.Height;
    *out_row_size = *out_width * Format::PixelSize(texture->format);
    if ((u64)*out_row_size * *out_height > description.OutBufferSize) {
        KERROR("[TextureAreaToRead]: %ux%u pixels don't fit in %u bytes", *out_width, *out_height, description.OutBufferSize);
        return false;
    }

    return true;
}

// Checks that `size` bytes hold the whole texture
// Returns false if they don't or the handle isn't valid
template <typename T> static bool TextureFits(const Pool<T, Texture>* pool, Handle<Texture> handle, u64 size) {
    const Texture* texture = pool->GetAuxiliaryData(handle);
    if (!texture) {
        KERROR("[TextureFits]: The texture handle isn't valid");
        return false;
    }

    u64 texture_size = (u64)texture->width * (u64)texture->height * Format::PixelSize(texture->format);
    if (size < texture_size) {
        KERROR("[TextureFits]: %s takes %llu bytes, but there are only %llu to fill it with", texture->debug_name, texture_size, size);
        return false;
    }

    return true;
}

// Returns how many bytes the buffer has from `offset` on, or 0 if the handle isn't valid
template <typename T> static u64 BytesAfter(const Pool<T, Buffer>* pool, Handle<Buffer> handle, u64 offset) {
    const Buffer* buffer = pool->GetAuxiliaryData(handle);
    return buffer && offset < buffer->size ? buffer->size - offset : 0;
}

// Checks that UploadBuffer stays inside both buffers
// Returns false if it doesn't or a handle isn't valid
template <typename T> static bool UploadFits(const Pool<T, Buffer>* pool, const UploadBufferDescription& description) {
    const Buffer* source = pool->GetAuxiliaryData(description.src_buffer);
    const Buffer* destination = pool->GetAuxiliaryData(description.dst_buffer);
    if (!source || !destination) {
        KERROR("[UploadFits]: The %s buffer's handle isn't valid", source ? "destination" : "source");
        return false;
    }

    u64 source_size = BytesAfter(pool, description.src_buffer, description.src_offset);
    u64 destination_size = BytesAfter(pool, description.dst_buffer, description.dst_offset);
    if (description.size > source_size || description.size > destination_size) {
        KERROR("[UploadFits]: %llu bytes don't fit: after their offsets, the source has %llu and the destination %llu", description.size, source_size, destination_size);
        return false;
    }

    return true;
}

//
// Frame memory, for every graphics API's AllocateFrameMemory
//

#define KRAFT_FRAME_MEMORY_MIN_BLOCK_SIZE KRAFT_SIZE_MB(4)
// Each new block is twice the size of the last one, up to this; a bigger request gets a block of its own size
#define KRAFT_FRAME_MEMORY_MAX_BLOCK_SIZE KRAFT_SIZE_MB(128)
#define KRAFT_FRAME_MEMORY_MAX_BLOCKS 32
// Such as vertices, indices and uploads
#define KRAFT_FRAME_MEMORY_MAX_USAGES 8
// A block is destroyed after its frame slot goes this many turns without using it
#define KRAFT_FRAME_MEMORY_IDLE_TURNS 240

struct FrameMemoryBlock
{
    Handle<Buffer> buffer;
    u64            size;
};

struct FrameMemory
{
    u64              usage;
    FrameMemoryBlock blocks[KRAFT_FRAME_MEMORY_MAX_BLOCKS];
    u32              block_count;
    // The block in use, and how many of its bytes are taken
    u32              current;
    u64              used;
    // CPU address of the current block, or null until the next allocation looks it up
    // Cached because an app can allocate thousands of times a frame
    u8*              data;
    u32              idle_turns;
};

struct FrameMemoryAllocator
{
    FrameMemory slots[KRAFT_RENDERER_MAX_FRAMES_IN_FLIGHT][KRAFT_FRAME_MEMORY_MAX_USAGES];
    u32         slot;
};

// Makes all of a frame slot's memory free to give out again
// Also destroys a block that hasn't been used for a long time, such as memory only needed while loading
[[maybe_unused]] static void FrameMemoryStartFrame(FrameMemoryAllocator* allocator, u64 frame_slot) {
    allocator->slot = (u32)(frame_slot % KRAFT_RENDERER_MAX_FRAMES_IN_FLIGHT);
    for (u32 i = 0; i < KRAFT_FRAME_MEMORY_MAX_USAGES; i++) {
        FrameMemory* memory = &allocator->slots[allocator->slot][i];
        bool         idle = memory->current + 1 < memory->block_count;
        memory->idle_turns = idle ? memory->idle_turns + 1 : 0;
        if (memory->idle_turns > KRAFT_FRAME_MEMORY_IDLE_TURNS) {
            ResourceManager->DestroyBuffer(memory->blocks[--memory->block_count].buffer);
            memory->idle_turns = 0;
        }

        memory->current = 0;
        memory->used = 0;
        memory->data = nullptr;
    }
}

// Gives out `size` bytes from the frame slot's blocks, and makes a new block when they're full
// For example, a 3 MB request takes the start of a 4 MB block; a 2 MB one after it doesn't fit, so it goes in the next block
// The slot's next frame starts at the first block again, so after a few frames nothing new is allocated
[[maybe_unused]] static BufferView FrameMemoryAllocate(FrameMemoryAllocator* allocator, u64 size, u64 alignment, u64 usage) {
    FrameMemory* memory = nullptr;
    for (u32 i = 0; i < KRAFT_FRAME_MEMORY_MAX_USAGES && !memory; i++) {
        FrameMemory* candidate = &allocator->slots[allocator->slot][i];
        if (candidate->usage == usage || candidate->usage == 0) {
            memory = candidate;
            memory->usage = usage;
        }
    }

    if (!memory) {
        KERROR("[AllocateFrameMemory]: Frame memory is already kept for %d different buffer usages", KRAFT_FRAME_MEMORY_MAX_USAGES);
        return {};
    }

    while (true) {
        bool make_block = memory->current == memory->block_count;
        if (!make_block) {
            FrameMemoryBlock* block = &memory->blocks[memory->current];
            u64               offset = math::AlignUp(memory->used, alignment);
            if (offset + size <= block->size) {
                memory->data = memory->data ? memory->data : ResourceManager->GetBufferData(block->buffer);
                if (!memory->data) {
                    return {};
                }

                memory->used = offset + size;
                return {
                    .GPUBuffer = block->buffer,
                    .Ptr = memory->data + offset,
                    .Offset = offset,
                };
            }

            // Leave a partly used block and try the next one
            // An empty block that's too small would be skipped every frame, so replace it with a bigger one
            if (memory->used > 0) {
                memory->current++;
                memory->used = 0;
                memory->data = nullptr;
                continue;
            }

            ResourceManager->DestroyBuffer(block->buffer);
        } else if (memory->block_count == KRAFT_FRAME_MEMORY_MAX_BLOCKS) {
            KERROR("[AllocateFrameMemory]: The frame slot has all %d of its blocks for this usage, so %llu bytes can't be given out", KRAFT_FRAME_MEMORY_MAX_BLOCKS, size);
            return {};
        }

        u64 last_size = memory->block_count > 0 ? memory->blocks[memory->block_count - 1].size : 0;
        u64 block_size = math::Clamp(last_size * 2, (u64)KRAFT_FRAME_MEMORY_MIN_BLOCK_SIZE, (u64)KRAFT_FRAME_MEMORY_MAX_BLOCK_SIZE);
        // A single big request gets a block of exactly that size
        block_size = !make_block || size > block_size ? size : block_size;
        // The CPU reads these back, which is very slow without caching
        u64            cached = usage == BUFFER_USAGE_FLAGS_TRANSFER_DST ? MEMORY_PROPERTY_FLAGS_HOST_CACHED : 0;
        Handle<Buffer> buffer = ResourceManager->CreateBuffer({
            .DebugName = "FrameMemory",
            .Size = block_size,
            .UsageFlags = usage,
            .MemoryPropertyFlags = MEMORY_PROPERTY_FLAGS_HOST_VISIBLE | MEMORY_PROPERTY_FLAGS_HOST_COHERENT | cached,
            .MapMemory = true,
        });

        if (!buffer) {
            KERROR("[AllocateFrameMemory]: A block of %llu bytes couldn't be made", block_size);
            memory->block_count = memory->current;
            return {};
        }

        memory->blocks[memory->current] = {buffer, block_size};
        memory->data = nullptr;
        memory->block_count += make_block ? 1 : 0;
    }
}

} // namespace kraft::r