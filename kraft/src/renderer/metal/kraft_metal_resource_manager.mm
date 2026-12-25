#pragma once

#include <renderer/metal/kraft_metal_device.mm>

namespace kraft::r {

#define KRAFT_METAL_MAX_BIND_GROUP_ENTRIES 8
// [[stage_in]] reads vertices from the first one, and push constants are [[buffer(1)]] in the shaders
#define KRAFT_METAL_VERTEX_BUFFER_INDEX 0
#define KRAFT_METAL_CONSTANTS_BUFFER_INDEX 1

struct MetalTexture
{
    id<MTLTexture> texture;
};

struct MetalTextureSampler
{
    id<MTLSamplerState> sampler;
};

struct MetalBuffer
{
    id<MTLBuffer> buffer;
};

struct MetalBindGroup
{
    struct
    {
        // [[texture(slot)]] and [[sampler(slot)]]
        u32                 slot;
        // Either can be nil; both are retained, so they outlive the texture and sampler handles
        id<MTLTexture>      texture;
        id<MTLSamplerState> sampler;
    } entries[KRAFT_METAL_MAX_BIND_GROUP_ENTRIES];

    u32 entry_count;
    // ShaderStageFlags
    u64 stages;
};

struct MetalPipeline
{
    id<MTLRenderPipelineState> state;
    MTLCullMode                cull_mode;
    MTLTriangleFillMode        fill_mode;
    // ShaderStageFlags
    u64                        push_constant_stages;
};

struct MetalResourceManagerState
{
    Pool<MetalTexture, Texture>               texture_pool;
    Pool<MetalTextureSampler, TextureSampler> texture_sampler_pool;
    Pool<MetalBuffer, Buffer>                 buffer_pool;
    Pool<MetalBindGroup, BindGroup>           bind_group_pool;
    Pool<MetalPipeline, Pipeline>             pipeline_pool;
    FrameMemoryAllocator                      frame_memory;
};

static MetalResourceManagerState* g_metal_resources = nullptr;

template <typename T> static void MetalRelease(T* object) {
    [*object release];
    *object = nil;
}

//
// Conversions to Metal values
//

// Converts a format, or returns MTLPixelFormatInvalid if it isn't supported
static MTLPixelFormat ToMetalFormat(Format::Enum format) {
    switch (format) {
        case Format::R8_UNORM:    return MTLPixelFormatR8Unorm;
        case Format::R32_SFLOAT:  return MTLPixelFormatR32Float;
        case Format::RGBA8_UNORM: return MTLPixelFormatRGBA8Unorm;
        case Format::BGRA8_UNORM: return MTLPixelFormatBGRA8Unorm;
        default:                  return MTLPixelFormatInvalid;
    }
}

static MTLVertexFormat ToMetalVertexFormat(ShaderDataType::Enum type) {
    switch (type) {
        case ShaderDataType::Float:   return MTLVertexFormatFloat;
        case ShaderDataType::Float2:  return MTLVertexFormatFloat2;
        case ShaderDataType::Float3:  return MTLVertexFormatFloat3;
        case ShaderDataType::Float4:  return MTLVertexFormatFloat4;
        case ShaderDataType::Byte:    return MTLVertexFormatChar;
        case ShaderDataType::Byte4N:  return MTLVertexFormatChar4Normalized;
        case ShaderDataType::UByte:   return MTLVertexFormatUChar;
        case ShaderDataType::UByte4N: return MTLVertexFormatUChar4Normalized;
        case ShaderDataType::Short2:  return MTLVertexFormatShort2;
        case ShaderDataType::Short2N: return MTLVertexFormatShort2Normalized;
        case ShaderDataType::Short4:  return MTLVertexFormatShort4;
        case ShaderDataType::Short4N: return MTLVertexFormatShort4Normalized;
        case ShaderDataType::UInt:    return MTLVertexFormatUInt;
        case ShaderDataType::UInt2:   return MTLVertexFormatUInt2;
        case ShaderDataType::UInt4:   return MTLVertexFormatUInt4;
        default:                      return MTLVertexFormatInvalid;
    }
}

static MTLBlendFactor ToMetalBlendFactor(BlendFactor::Enum value) {
    static const MTLBlendFactor mapping[BlendFactor::Count] = {
        MTLBlendFactorZero,
        MTLBlendFactorOne,
        MTLBlendFactorSourceColor,
        MTLBlendFactorOneMinusSourceColor,
        MTLBlendFactorDestinationColor,
        MTLBlendFactorOneMinusDestinationColor,
        MTLBlendFactorSourceAlpha,
        MTLBlendFactorOneMinusSourceAlpha,
        MTLBlendFactorDestinationAlpha,
        MTLBlendFactorOneMinusDestinationAlpha,
    };

    return mapping[value];
}

static MTLBlendOperation ToMetalBlendOperation(BlendOp::Enum value) {
    static const MTLBlendOperation mapping[BlendOp::Count] = {MTLBlendOperationAdd, MTLBlendOperationSubtract, MTLBlendOperationReverseSubtract, MTLBlendOperationMin, MTLBlendOperationMax};

    return mapping[value];
}

static MTLCompareFunction ToMetalCompareFunction(CompareOp::Enum value) {
    static const MTLCompareFunction mapping[CompareOp::Count] = {
        MTLCompareFunctionNever,
        MTLCompareFunctionLess,
        MTLCompareFunctionEqual,
        MTLCompareFunctionLessEqual,
        MTLCompareFunctionGreater,
        MTLCompareFunctionNotEqual,
        MTLCompareFunctionGreaterEqual,
        MTLCompareFunctionAlways,
    };

    return mapping[value];
}

static MTLSamplerAddressMode ToMetalAddressMode(TextureWrapMode::Enum value) {
    static const MTLSamplerAddressMode mapping[TextureWrapMode::Count] = {
        MTLSamplerAddressModeRepeat,
        MTLSamplerAddressModeMirrorRepeat,
        MTLSamplerAddressModeClampToEdge,
        MTLSamplerAddressModeClampToBorderColor,
    };

    return mapping[value];
}

// Converts a channel's swizzle
// channel: 0 to 3 for red, green, blue and alpha; used for TextureSwizzle::Identity
static MTLTextureSwizzle ToMetalSwizzle(TextureSwizzle::Enum value, u32 channel) {
    static const MTLTextureSwizzle own[4] = {MTLTextureSwizzleRed, MTLTextureSwizzleGreen, MTLTextureSwizzleBlue, MTLTextureSwizzleAlpha};
    static const MTLTextureSwizzle mapping[TextureSwizzle::Count] = {
        MTLTextureSwizzleZero,
        MTLTextureSwizzleZero,
        MTLTextureSwizzleOne,
        MTLTextureSwizzleRed,
        MTLTextureSwizzleGreen,
        MTLTextureSwizzleBlue,
        MTLTextureSwizzleAlpha,
    };

    return value == TextureSwizzle::Identity ? own[channel] : mapping[value];
}

//
// Copies the CPU waits for
//

// Runs the copies `record` records, and waits for the GPU to finish them
template <typename Fn> static void MetalCopyNow(Fn record) {
    @autoreleasepool {
        id<MTLCommandBuffer>      command_buffer = [g_metal_device.queue commandBuffer];
        id<MTLBlitCommandEncoder> blit = [command_buffer blitCommandEncoder];
        record(blit);
        [blit endEncoding];
        [command_buffer commit];
        [command_buffer waitUntilCompleted];
    }
}

//
// Textures and samplers
//

static Handle<Texture> MetalCreateTexture(const TextureDescription& description) {
    MTLPixelFormat format = ToMetalFormat(description.format);
    if (format == MTLPixelFormatInvalid || description.type != TextureType::Type2D || description.sample_count != TEXTURE_SAMPLE_COUNT_FLAGS_1) {
        KERROR("[metal] %s can't be made: only 2D textures with one sample per pixel are, and %s has to be a format Metal has", description.debug_name, Format::String(description.format));
        return Handle<Texture>::Invalid();
    }

    MTLTextureDescriptor* descriptor = [[MTLTextureDescriptor alloc] init];
    descriptor.textureType = MTLTextureType2D;
    descriptor.width = (NSUInteger)description.dimensions.x;
    descriptor.height = (NSUInteger)description.dimensions.y;
    descriptor.mipmapLevelCount = description.mip_levels;
    descriptor.pixelFormat = format;
    descriptor.usage = MTLTextureUsageUnknown;
    descriptor.usage |= (description.usage & TEXTURE_USAGE_FLAGS_SAMPLED) ? MTLTextureUsageShaderRead : 0;
    descriptor.usage |= (description.usage & TEXTURE_USAGE_FLAGS_COLOR_ATTACHMENT) ? MTLTextureUsageRenderTarget : 0;
    descriptor.storageMode = g_metal_device.device.hasUnifiedMemory ? MTLStorageModeShared : MTLStorageModeManaged;

    bool swizzled = false;
    for (u32 channel = 0; channel < KRAFT_C_ARRAY_SIZE(description.swizzle); channel++) {
        swizzled = swizzled || description.swizzle[channel] != TextureSwizzle::Identity;
    }

    if (swizzled) {
        descriptor.swizzle = MTLTextureSwizzleChannelsMake(
            ToMetalSwizzle(description.swizzle[0], 0), ToMetalSwizzle(description.swizzle[1], 1), ToMetalSwizzle(description.swizzle[2], 2), ToMetalSwizzle(description.swizzle[3], 3)
        );
    }

    MetalTexture output = {.texture = [g_metal_device.device newTextureWithDescriptor:descriptor]};
    [descriptor release];
    if (!output.texture) {
        KERROR("[metal] %s, %dx%d, couldn't be made", description.debug_name, (int)description.dimensions.x, (int)description.dimensions.y);
        return Handle<Texture>::Invalid();
    }

    @autoreleasepool {
        output.texture.label = [NSString stringWithUTF8String:description.debug_name];
    }

    return g_metal_resources->texture_pool.Insert(TextureMetadataFor(description), output);
}

static Handle<TextureSampler> MetalCreateTextureSampler(const TextureSamplerDescription& description) {
    Handle<TextureSampler> existing = FindTextureSampler(&g_metal_resources->texture_sampler_pool, description);
    if (existing) {
        return existing;
    }

    MTLSamplerDescriptor* descriptor = [[MTLSamplerDescriptor alloc] init];
    descriptor.minFilter = description.min_filter == TextureFilter::Linear ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
    descriptor.magFilter = description.mag_filter == TextureFilter::Linear ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
    descriptor.mipFilter = description.mip_map_mode == TextureMipMapMode::Linear ? MTLSamplerMipFilterLinear : MTLSamplerMipFilterNearest;
    descriptor.sAddressMode = ToMetalAddressMode(description.wrap_mode_u);
    descriptor.tAddressMode = ToMetalAddressMode(description.wrap_mode_v);
    descriptor.rAddressMode = ToMetalAddressMode(description.wrap_mode_w);
    descriptor.borderColor = MTLSamplerBorderColorOpaqueBlack;
    descriptor.maxAnisotropy = description.anisotropy_enabled ? 16 : 1;
    descriptor.compareFunction = ToMetalCompareFunction(description.compare);
    MetalTextureSampler output = {.sampler = [g_metal_device.device newSamplerStateWithDescriptor:descriptor]};
    [descriptor release];
    KASSERT(output.sampler);
    return g_metal_resources->texture_sampler_pool.Insert(TextureSampler{.description = description}, output);
}

static bool MetalWriteTexture(Handle<Texture> handle, const void* pixels, u64 size) {
    if (!TextureFits(&g_metal_resources->texture_pool, handle, pixels ? size : UINT64_MAX)) {
        return false;
    }

    MetalTexture* texture = g_metal_resources->texture_pool.Get(handle);
    Texture*      metadata = g_metal_resources->texture_pool.GetAuxiliaryData(handle);
    u64           row_size = (u64)metadata->width * Format::PixelSize(metadata->format);
    TempArena     scratch = ScratchBegin(nullptr, 0);
    if (!pixels) {
        pixels = ArenaPushArray(scratch.arena, u8, row_size * (u64)metadata->height);
    }

    // The CPU writes directly to the texture, and the last frame may still be using it
    MetalWaitForGpu();
    MTLRegion region = MTLRegionMake2D(0, 0, (NSUInteger)metadata->width, (NSUInteger)metadata->height);
    [texture->texture replaceRegion:region mipmapLevel:0 withBytes:pixels bytesPerRow:row_size];
    ScratchEnd(scratch);
    return true;
}

static bool MetalReadTextureData(const ReadTextureDataDescription& description) {
    u32 width, height, row_size;
    if (!TextureAreaToRead(&g_metal_resources->texture_pool, description, &width, &height, &row_size)) {
        return false;
    }

    MetalWaitForGpu();
    id<MTLTexture> source = g_metal_resources->texture_pool.Get(description.SrcTexture)->texture;
    if (source.storageMode == MTLStorageModeManaged) {
        // Copies what the GPU drew to the CPU's side of the texture
        MetalCopyNow([&](id<MTLBlitCommandEncoder> blit) { [blit synchronizeResource:source]; });
    }

    [source getBytes:description.OutBuffer bytesPerRow:row_size fromRegion:MTLRegionMake2D(description.OffsetX, description.OffsetY, width, height) mipmapLevel:0];
    return true;
}

static void MetalDestroyTexture(Handle<Texture> handle) {
    g_metal_resources->texture_pool.MarkForDelete(handle);
}

static Texture* MetalGetTextureMetadata(Handle<Texture> handle) {
    return g_metal_resources->texture_pool.GetAuxiliaryData(handle);
}

//
// Buffers
//

static Handle<Buffer> MetalCreateBuffer(const BufferDescription& description) {
    // Write-combined memory is faster to write but very slow to read, so only use it for vertices and indices
    MTLResourceOptions options = MTLResourceStorageModePrivate;
    if (description.MemoryPropertyFlags & MEMORY_PROPERTY_FLAGS_HOST_VISIBLE) {
        bool written_only = (description.UsageFlags & (BUFFER_USAGE_FLAGS_VERTEX_BUFFER | BUFFER_USAGE_FLAGS_INDEX_BUFFER)) && !(description.MemoryPropertyFlags & MEMORY_PROPERTY_FLAGS_HOST_CACHED);
        options = MTLResourceStorageModeShared | (written_only ? MTLResourceCPUCacheModeWriteCombined : MTLResourceCPUCacheModeDefaultCache);
    }

    MetalBuffer output = {.buffer = [g_metal_device.device newBufferWithLength:(NSUInteger)description.Size options:options]};
    if (!output.buffer) {
        KERROR("[metal] %s, %llu bytes, couldn't be made", description.DebugName, (unsigned long long)description.Size);
        return Handle<Buffer>::Invalid();
    }

    @autoreleasepool {
        output.buffer.label = [NSString stringWithUTF8String:description.DebugName];
    }

    void* contents = output.buffer.storageMode == MTLStorageModePrivate ? nullptr : output.buffer.contents;
    return g_metal_resources->buffer_pool.Insert({.size = description.Size, .ptr = contents}, output);
}

static void MetalDestroyBuffer(Handle<Buffer> handle) {
    g_metal_resources->buffer_pool.MarkForDelete(handle);
}

// Returns the buffer's address, or null if the CPU can't access it
static u8* MetalGetBufferData(Handle<Buffer> handle) {
    Buffer* metadata = g_metal_resources->buffer_pool.GetAuxiliaryData(handle);
    return metadata ? (u8*)metadata->ptr : nullptr;
}

static bool MetalUploadBuffer(const UploadBufferDescription& description) {
    if (!UploadFits(&g_metal_resources->buffer_pool, description)) {
        return false;
    }

    MetalBuffer* source = g_metal_resources->buffer_pool.Get(description.src_buffer);
    MetalBuffer* destination = g_metal_resources->buffer_pool.Get(description.dst_buffer);
    MetalCopyNow([&](id<MTLBlitCommandEncoder> blit) {
        [blit copyFromBuffer:source->buffer sourceOffset:description.src_offset toBuffer:destination->buffer destinationOffset:description.dst_offset size:description.size];
    });

    return true;
}

static bool MetalUploadTexture(Handle<Texture> texture, Handle<Buffer> buffer, u64 buffer_offset) {
    u8* data = MetalGetBufferData(buffer);
    return data && MetalWriteTexture(texture, data + buffer_offset, BytesAfter(&g_metal_resources->buffer_pool, buffer, buffer_offset));
}

static BufferView MetalAllocateFrameMemory(u64 size, u64 alignment, u64 usage) {
    return FrameMemoryAllocate(&g_metal_resources->frame_memory, size, alignment, usage);
}

//
// Bind groups and pipelines
//

static Handle<BindGroup> MetalCreateBindGroup(const BindGroupDescription& description) {
    if (description.entry_count > KRAFT_METAL_MAX_BIND_GROUP_ENTRIES) {
        KERROR("[metal] %s can't be made: it has %u entries, and %d fit", description.debug_name, description.entry_count, KRAFT_METAL_MAX_BIND_GROUP_ENTRIES);
        return Handle<BindGroup>::Invalid();
    }

    MetalBindGroup output = {.entry_count = description.entry_count, .stages = (u64)description.stage_flags};
    for (u32 i = 0; i < description.entry_count; i++) {
        const BindGroupEntry* entry = &description.entries[i];
        bool                  has_texture = entry->type == ResourceType::CombinedTextureSampler || entry->type == ResourceType::Texture;
        bool                  has_sampler = entry->type == ResourceType::CombinedTextureSampler || entry->type == ResourceType::Sampler;
        MetalTexture*         texture = has_texture ? g_metal_resources->texture_pool.Get(entry->texture) : nullptr;
        MetalTextureSampler*  sampler = has_sampler ? g_metal_resources->texture_sampler_pool.Get(entry->sampler) : nullptr;
        if ((!has_texture && !has_sampler) || (has_texture && !texture) || (has_sampler && !sampler)) {
            KERROR("[metal] %s can't be made: binding %u isn't a texture or a sampler", description.debug_name, entry->binding);
            return Handle<BindGroup>::Invalid();
        }

        output.entries[i].slot = entry->binding;
        output.entries[i].texture = texture ? texture->texture : nil;
        output.entries[i].sampler = sampler ? sampler->sampler : nil;
    }

    for (u32 i = 0; i < output.entry_count; i++) {
        [output.entries[i].texture retain];
        [output.entries[i].sampler retain];
    }

    return g_metal_resources->bind_group_pool.Insert({.set_index = description.set_index}, output);
}

static void MetalDestroyBindGroup(Handle<BindGroup> handle) {
    g_metal_resources->bind_group_pool.MarkForDelete(handle);
}

static Handle<Pipeline> MetalCreatePipeline(const PipelineDescription& description) {
    if (!PipelineIsPortable(description)) {
        return Handle<Pipeline>::Invalid();
    }

    MetalPipeline output = {
        .cull_mode = description.cull_mode == CullModeFlags::None ? MTLCullModeNone : (description.cull_mode == CullModeFlags::Front ? MTLCullModeFront : MTLCullModeBack),
        .fill_mode = description.polygon_mode == PolygonMode::Line ? MTLTriangleFillModeLines : MTLTriangleFillModeFill,
        .push_constant_stages = description.push_constant_stages,
    };

    @autoreleasepool {
        MTLRenderPipelineDescriptor* descriptor = [[[MTLRenderPipelineDescriptor alloc] init] autorelease];
        for (u32 i = 0; i < description.stage_count; i++) {
            const PipelineShaderStage* stage = &description.stages[i];
            NSError*                   library_error = nil;
            dispatch_data_t            bytes = dispatch_data_create(stage->code, stage->code_size, nullptr, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
            id<MTLLibrary>             library = [[g_metal_device.device newLibraryWithData:bytes error:&library_error] autorelease];
            dispatch_release(bytes);
            if (!library) {
                KERROR("[metal] CreatePipeline: The shader library doesn't load: %s", library_error.localizedDescription.UTF8String);
                return Handle<Pipeline>::Invalid();
            }

            id<MTLFunction> function = [[library newFunctionWithName:[NSString stringWithUTF8String:stage->entry_point]] autorelease];
            if (!function) {
                KERROR("[metal] CreatePipeline: The shader library has no function %s", stage->entry_point);
                return Handle<Pipeline>::Invalid();
            }

            if (stage->stage == SHADER_STAGE_FLAGS_VERTEX) {
                descriptor.vertexFunction = function;
            } else if (stage->stage == SHADER_STAGE_FLAGS_FRAGMENT) {
                descriptor.fragmentFunction = function;
            }
        }

        if (description.vertex_stride > 0) {
            MTLVertexDescriptor* vertices = [MTLVertexDescriptor vertexDescriptor];
            for (u32 i = 0; i < description.vertex_attribute_count; i++) {
                const PipelineVertexAttribute* attribute = &description.vertex_attributes[i];
                vertices.attributes[attribute->location].format = ToMetalVertexFormat(attribute->format);
                vertices.attributes[attribute->location].offset = attribute->offset;
                vertices.attributes[attribute->location].bufferIndex = KRAFT_METAL_VERTEX_BUFFER_INDEX;
            }

            vertices.layouts[KRAFT_METAL_VERTEX_BUFFER_INDEX].stride = description.vertex_stride;
            vertices.layouts[KRAFT_METAL_VERTEX_BUFFER_INDEX].stepFunction = MTLVertexStepFunctionPerVertex;
            descriptor.vertexDescriptor = vertices;
        }

        MTLRenderPipelineColorAttachmentDescriptor* color = descriptor.colorAttachments[0];
        color.pixelFormat = ToMetalFormat(description.color_format);
        color.blendingEnabled = description.blend;
        color.sourceRGBBlendFactor = ToMetalBlendFactor(description.blend_state.src_color_blend_factor);
        color.destinationRGBBlendFactor = ToMetalBlendFactor(description.blend_state.dst_color_blend_factor);
        color.rgbBlendOperation = ToMetalBlendOperation(description.blend_state.color_blend_op);
        color.sourceAlphaBlendFactor = ToMetalBlendFactor(description.blend_state.src_alpha_blend_factor);
        color.destinationAlphaBlendFactor = ToMetalBlendFactor(description.blend_state.dst_alpha_blend_factor);
        color.alphaBlendOperation = ToMetalBlendOperation(description.blend_state.alpha_blend_op);
        descriptor.label = description.debug_name ? [NSString stringWithUTF8String:description.debug_name] : nil;

        NSError* error = nil;
        output.state = [g_metal_device.device newRenderPipelineStateWithDescriptor:descriptor error:&error];
        if (!output.state) {
            KERROR("[metal] CreatePipeline: Making %s failed: %s", description.debug_name ? description.debug_name : "a pipeline", error.localizedDescription.UTF8String);
            return Handle<Pipeline>::Invalid();
        }
    }

    return g_metal_resources->pipeline_pool.Insert({.set_count = description.set_count}, output);
}

static void MetalDestroyPipeline(Handle<Pipeline> handle) {
    g_metal_resources->pipeline_pool.MarkForDelete(handle);
}

//
// Frames, and the ResourceManager itself
//

static void MetalStartResourceFrame(u64 frame_slot) {
    FrameMemoryStartFrame(&g_metal_resources->frame_memory, frame_slot);
}

static void MetalCleanupTexture(MetalTexture* texture) {
    MetalRelease(&texture->texture);
}

static void MetalCleanupTextureSampler(MetalTextureSampler* sampler) {
    MetalRelease(&sampler->sampler);
}

static void MetalCleanupBuffer(MetalBuffer* buffer) {
    MetalRelease(&buffer->buffer);
}

static void MetalCleanupBindGroup(MetalBindGroup* bind_group) {
    for (u32 i = 0; i < bind_group->entry_count; i++) {
        MetalRelease(&bind_group->entries[i].texture);
        MetalRelease(&bind_group->entries[i].sampler);
    }
}

static void MetalCleanupPipeline(MetalPipeline* pipeline) {
    MetalRelease(&pipeline->state);
}

static void MetalEndResourceFrame(u64 frame_number) {
    (void)frame_number;
    g_metal_resources->texture_pool.Cleanup(MetalCleanupTexture);
    g_metal_resources->buffer_pool.Cleanup(MetalCleanupBuffer);
    g_metal_resources->bind_group_pool.Cleanup(MetalCleanupBindGroup);
    g_metal_resources->pipeline_pool.Cleanup(MetalCleanupPipeline);
}

static void MetalClearResources() {
    g_metal_resources->bind_group_pool.CleanupAll(MetalCleanupBindGroup);
    g_metal_resources->texture_pool.CleanupAll(MetalCleanupTexture);
    g_metal_resources->texture_sampler_pool.CleanupAll(MetalCleanupTextureSampler);
    g_metal_resources->buffer_pool.CleanupAll(MetalCleanupBuffer);
    g_metal_resources->pipeline_pool.CleanupAll(MetalCleanupPipeline);
}

static struct ResourceManager* MetalCreateResourceManager(ArenaAllocator* arena, u32 texture_capacity) {
    g_metal_resources = ArenaPush(arena, MetalResourceManagerState);
    g_metal_resources->texture_pool.Grow((u16)texture_capacity);
    g_metal_resources->texture_sampler_pool.Grow(4);
    g_metal_resources->buffer_pool.Grow(64);
    g_metal_resources->bind_group_pool.Grow(128);
    g_metal_resources->pipeline_pool.Grow(16);

    struct ResourceManager* api = ArenaPush(arena, struct ResourceManager);
    api->Clear = MetalClearResources;
    api->CreateTexture = MetalCreateTexture;
    api->CreateTextureSampler = MetalCreateTextureSampler;
    api->CreateBuffer = MetalCreateBuffer;
    api->CreateBindGroup = MetalCreateBindGroup;
    api->CreatePipeline = MetalCreatePipeline;
    api->DestroyTexture = MetalDestroyTexture;
    api->DestroyBuffer = MetalDestroyBuffer;
    api->DestroyBindGroup = MetalDestroyBindGroup;
    api->DestroyPipeline = MetalDestroyPipeline;
    api->GetBufferData = MetalGetBufferData;
    api->AllocateFrameMemory = MetalAllocateFrameMemory;
    api->UploadTexture = MetalUploadTexture;
    api->WriteTexture = MetalWriteTexture;
    api->UploadBuffer = MetalUploadBuffer;
    api->ReadTextureData = MetalReadTextureData;
    api->GetTextureMetadata = MetalGetTextureMetadata;
    api->StartFrame = MetalStartResourceFrame;
    api->EndFrame = MetalEndResourceFrame;
    return api;
}

static void MetalDestroyResourceManager() {
    MetalClearResources();
    g_metal_resources->texture_pool.Destroy();
    g_metal_resources->texture_sampler_pool.Destroy();
    g_metal_resources->buffer_pool.Destroy();
    g_metal_resources->bind_group_pool.Destroy();
    g_metal_resources->pipeline_pool.Destroy();
    g_metal_resources = nullptr;
}

} // namespace kraft::r
