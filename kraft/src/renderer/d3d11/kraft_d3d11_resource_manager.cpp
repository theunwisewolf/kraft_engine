#pragma once

#include <renderer/d3d11/kraft_d3d11_device.cpp>

namespace kraft::r {

#define KRAFT_D3D11_MAX_BIND_GROUP_ENTRIES 8
// Must be more than KRAFT_FRAME_MEMORY_MAX_USAGES
#define KRAFT_D3D11_MAX_MAPPED_BUFFERS 16

struct D3d11Texture
{
    ID3D11Texture2D*          texture;
    // Null if shaders can't read the texture
    ID3D11ShaderResourceView* view;
};

struct D3d11TextureSampler
{
    ID3D11SamplerState* sampler;
};

struct D3d11Buffer
{
    ID3D11Buffer* buffer;
    D3D11_USAGE   usage;
    // See D3d11GetBufferData
    u64           mapped_frame;
};

struct D3d11BindGroup
{
    struct
    {
        // t and s register
        u32                       slot;
        // Either can be null; the bind group holds a reference to both, so they outlive the texture and sampler handles
        ID3D11ShaderResourceView* view;
        ID3D11SamplerState*       sampler;
    } entries[KRAFT_D3D11_MAX_BIND_GROUP_ENTRIES];

    u32 entry_count;
    // ShaderStageFlags
    u64 stages;
};

struct D3d11Pipeline
{
    ID3D11VertexShader*    vertex_shader;
    ID3D11PixelShader*     pixel_shader;
    ID3D11InputLayout*     input_layout;
    ID3D11BlendState*      blend;
    ID3D11RasterizerState* rasterizer;
    u32                    vertex_stride;
    // Hash of the vertex shader and layout; pipelines with the same hash share them
    u64                    vertex_key;
};

struct D3d11ResourceManagerState
{
    Pool<D3d11Texture, Texture>               texture_pool;
    Pool<D3d11TextureSampler, TextureSampler> texture_sampler_pool;
    Pool<D3d11Buffer, Buffer>                 buffer_pool;
    Pool<D3d11BindGroup, BindGroup>           bind_group_pool;
    Pool<D3d11Pipeline, Pipeline>             pipeline_pool;
    FrameMemoryAllocator                      frame_memory;
    u64                                       frame_number;
    // Unmapped before the GPU reads them; see D3d11UnmapBuffers
    Handle<Buffer>                            mapped_buffers[KRAFT_D3D11_MAX_MAPPED_BUFFERS];
    u32                                       mapped_buffer_count;
};

static D3d11ResourceManagerState* g_d3d11_resources = nullptr;

//
// Conversions to Direct3D values
//

// Converts a format, or returns DXGI_FORMAT_UNKNOWN if it isn't supported
static DXGI_FORMAT ToD3d11Format(Format::Enum format) {
    switch (format) {
        case Format::R8_UNORM:    return DXGI_FORMAT_R8_UNORM;
        case Format::R32_SFLOAT:  return DXGI_FORMAT_R32_FLOAT;
        case Format::RGBA8_UNORM: return DXGI_FORMAT_R8G8B8A8_UNORM;
        case Format::BGRA8_UNORM: return DXGI_FORMAT_B8G8R8A8_UNORM;
        default:                  return DXGI_FORMAT_UNKNOWN;
    }
}

static DXGI_FORMAT ToD3d11Format(ShaderDataType::Enum type) {
    switch (type) {
        case ShaderDataType::Float:   return DXGI_FORMAT_R32_FLOAT;
        case ShaderDataType::Float2:  return DXGI_FORMAT_R32G32_FLOAT;
        case ShaderDataType::Float3:  return DXGI_FORMAT_R32G32B32_FLOAT;
        case ShaderDataType::Float4:  return DXGI_FORMAT_R32G32B32A32_FLOAT;
        case ShaderDataType::Byte:    return DXGI_FORMAT_R8_SINT;
        case ShaderDataType::Byte4N:  return DXGI_FORMAT_R8G8B8A8_SNORM;
        case ShaderDataType::UByte:   return DXGI_FORMAT_R8_UINT;
        case ShaderDataType::UByte4N: return DXGI_FORMAT_R8G8B8A8_UNORM;
        case ShaderDataType::Short2:  return DXGI_FORMAT_R16G16_SINT;
        case ShaderDataType::Short2N: return DXGI_FORMAT_R16G16_SNORM;
        case ShaderDataType::Short4:  return DXGI_FORMAT_R16G16B16A16_SINT;
        case ShaderDataType::Short4N: return DXGI_FORMAT_R16G16B16A16_SNORM;
        case ShaderDataType::UInt:    return DXGI_FORMAT_R32_UINT;
        case ShaderDataType::UInt2:   return DXGI_FORMAT_R32G32_UINT;
        case ShaderDataType::UInt4:   return DXGI_FORMAT_R32G32B32A32_UINT;
        default:                      return DXGI_FORMAT_UNKNOWN;
    }
}

// Converts a blend factor
// Direct3D doesn't allow color factors for alpha, so use the alpha version, which means the same thing there
static D3D11_BLEND ToD3d11Blend(BlendFactor::Enum factor, bool alpha) {
    static const D3D11_BLEND mapping[BlendFactor::Count] = {
        D3D11_BLEND_ZERO,
        D3D11_BLEND_ONE,
        D3D11_BLEND_SRC_COLOR,
        D3D11_BLEND_INV_SRC_COLOR,
        D3D11_BLEND_DEST_COLOR,
        D3D11_BLEND_INV_DEST_COLOR,
        D3D11_BLEND_SRC_ALPHA,
        D3D11_BLEND_INV_SRC_ALPHA,
        D3D11_BLEND_DEST_ALPHA,
        D3D11_BLEND_INV_DEST_ALPHA,
    };

    if (alpha && factor >= BlendFactor::SrcColor && factor <= BlendFactor::OneMinusDstColor) {
        factor = (BlendFactor::Enum)(factor + (BlendFactor::SrcAlpha - BlendFactor::SrcColor));
    }

    return mapping[factor];
}

static D3D11_BLEND_OP ToD3d11BlendOp(BlendOp::Enum value) {
    static const D3D11_BLEND_OP mapping[BlendOp::Count] = {D3D11_BLEND_OP_ADD, D3D11_BLEND_OP_SUBTRACT, D3D11_BLEND_OP_REV_SUBTRACT, D3D11_BLEND_OP_MIN, D3D11_BLEND_OP_MAX};

    return mapping[value];
}

static D3D11_COMPARISON_FUNC ToD3d11Comparison(CompareOp::Enum value) {
    static const D3D11_COMPARISON_FUNC mapping[CompareOp::Count] = {
        D3D11_COMPARISON_NEVER,
        D3D11_COMPARISON_LESS,
        D3D11_COMPARISON_EQUAL,
        D3D11_COMPARISON_LESS_EQUAL,
        D3D11_COMPARISON_GREATER,
        D3D11_COMPARISON_NOT_EQUAL,
        D3D11_COMPARISON_GREATER_EQUAL,
        D3D11_COMPARISON_ALWAYS,
    };

    return mapping[value];
}

static D3D11_TEXTURE_ADDRESS_MODE ToD3d11AddressMode(TextureWrapMode::Enum value) {
    static const D3D11_TEXTURE_ADDRESS_MODE mapping[TextureWrapMode::Count] = {
        D3D11_TEXTURE_ADDRESS_WRAP,
        D3D11_TEXTURE_ADDRESS_MIRROR,
        D3D11_TEXTURE_ADDRESS_CLAMP,
        D3D11_TEXTURE_ADDRESS_BORDER,
    };

    return mapping[value];
}

//
// Textures and samplers
//

static Handle<Texture> D3d11CreateTexture(const TextureDescription& description) {
    DXGI_FORMAT format = ToD3d11Format(description.format);
    if (format == DXGI_FORMAT_UNKNOWN || description.type != TextureType::Type2D || description.sample_count != TEXTURE_SAMPLE_COUNT_FLAGS_1) {
        KERROR("[d3d11] %s can't be made: only 2D textures with one sample per pixel are, and %s has to be a format Direct3D 11 has", description.debug_name, Format::String(description.format));
        return Handle<Texture>::Invalid();
    }

    for (u32 channel = 0; channel < KRAFT_C_ARRAY_SIZE(description.swizzle); channel++) {
        if (description.swizzle[channel] != TextureSwizzle::Identity) {
            KERROR("[d3d11] %s can't be made: Direct3D 11 can't swizzle a texture's channels, so the shader has to (GraphicsDevice::swizzles_textures)", description.debug_name);
            return Handle<Texture>::Invalid();
        }
    }

    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = (UINT)description.dimensions.x;
    desc.Height = (UINT)description.dimensions.y;
    desc.MipLevels = description.mip_levels;
    desc.ArraySize = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags |= (description.usage & TEXTURE_USAGE_FLAGS_SAMPLED) ? D3D11_BIND_SHADER_RESOURCE : 0;
    desc.BindFlags |= (description.usage & TEXTURE_USAGE_FLAGS_COLOR_ATTACHMENT) ? D3D11_BIND_RENDER_TARGET : 0;

    D3d11Texture output = {};
    HRESULT      result = g_d3d11_device.device->CreateTexture2D(&desc, nullptr, &output.texture);
    if (SUCCEEDED(result) && (desc.BindFlags & D3D11_BIND_SHADER_RESOURCE)) {
        // Only the first mip level has data
        D3D11_SHADER_RESOURCE_VIEW_DESC view = {};
        view.Format = format;
        view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        view.Texture2D.MipLevels = 1;
        result = g_d3d11_device.device->CreateShaderResourceView(output.texture, &view, &output.view);
    }

    if (FAILED(result)) {
        KERROR("[d3d11] %s, %ux%u, couldn't be made: 0x%08X", description.debug_name, desc.Width, desc.Height, (unsigned)result);
        D3d11Release(&output.texture);
        return Handle<Texture>::Invalid();
    }

    D3d11SetObjectName(output.texture, description.debug_name);
    return g_d3d11_resources->texture_pool.Insert(TextureMetadataFor(description), output);
}

static Handle<TextureSampler> D3d11CreateTextureSampler(const TextureSamplerDescription& description) {
    Handle<TextureSampler> existing = FindTextureSampler(&g_d3d11_resources->texture_sampler_pool, description);
    if (existing) {
        return existing;
    }

    bool                        compares = description.compare > CompareOp::Never;
    D3D11_FILTER_REDUCTION_TYPE reduction = compares ? D3D11_FILTER_REDUCTION_TYPE_COMPARISON : D3D11_FILTER_REDUCTION_TYPE_STANDARD;
    D3D11_FILTER_TYPE           min_filter = description.min_filter == TextureFilter::Linear ? D3D11_FILTER_TYPE_LINEAR : D3D11_FILTER_TYPE_POINT;
    D3D11_FILTER_TYPE           mag_filter = description.mag_filter == TextureFilter::Linear ? D3D11_FILTER_TYPE_LINEAR : D3D11_FILTER_TYPE_POINT;
    D3D11_FILTER_TYPE           mip_filter = description.mip_map_mode == TextureMipMapMode::Linear ? D3D11_FILTER_TYPE_LINEAR : D3D11_FILTER_TYPE_POINT;
    D3D11_SAMPLER_DESC          desc = {};
    desc.Filter = description.anisotropy_enabled ? D3D11_ENCODE_ANISOTROPIC_FILTER(reduction) : D3D11_ENCODE_BASIC_FILTER(min_filter, mag_filter, mip_filter, reduction);
    desc.AddressU = ToD3d11AddressMode(description.wrap_mode_u);
    desc.AddressV = ToD3d11AddressMode(description.wrap_mode_v);
    desc.AddressW = ToD3d11AddressMode(description.wrap_mode_w);
    desc.MaxAnisotropy = description.anisotropy_enabled ? 16 : 1;
    desc.ComparisonFunc = ToD3d11Comparison(description.compare);
    // Opaque black
    desc.BorderColor[3] = 1.0f;
    desc.MaxLOD = D3D11_FLOAT32_MAX;

    D3d11TextureSampler output = {};
    KRAFT_D3D11_CHECK(g_d3d11_device.device->CreateSamplerState(&desc, &output.sampler));
    D3d11SetObjectName(output.sampler, description.debug_name);
    return g_d3d11_resources->texture_sampler_pool.Insert(TextureSampler{.description = description}, output);
}

static bool D3d11WriteTexture(Handle<Texture> handle, const void* pixels, u64 size) {
    if (!TextureFits(&g_d3d11_resources->texture_pool, handle, pixels ? size : UINT64_MAX)) {
        return false;
    }

    D3d11Texture* texture = g_d3d11_resources->texture_pool.Get(handle);
    Texture*      metadata = g_d3d11_resources->texture_pool.GetAuxiliaryData(handle);
    u32           row_size = (u32)metadata->width * Format::PixelSize(metadata->format);
    TempArena     scratch = ScratchBegin(nullptr, 0);
    if (!pixels) {
        pixels = ArenaPushArray(scratch.arena, u8, (u64)row_size * (u64)metadata->height);
    }

    g_d3d11_device.context->UpdateSubresource(texture->texture, 0, nullptr, pixels, row_size, 0);
    ScratchEnd(scratch);
    return true;
}

// Copies part of a texture to memory the CPU can read; waits for the GPU
// Returns null on failure; otherwise the caller unmaps and releases the texture
static ID3D11Texture2D* D3d11CopyToReadable(ID3D11Texture2D* source, u32 x, u32 y, u32 width, u32 height, D3D11_MAPPED_SUBRESOURCE* out_mapped) {
    D3D11_TEXTURE2D_DESC desc = {};
    source->GetDesc(&desc);
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;

    ID3D11Texture2D* readable = nullptr;
    HRESULT          result = g_d3d11_device.device->CreateTexture2D(&desc, nullptr, &readable);
    if (SUCCEEDED(result)) {
        D3D11_BOX box = {x, y, 0, x + width, y + height, 1};
        g_d3d11_device.context->CopySubresourceRegion(readable, 0, 0, 0, 0, source, 0, &box);
        result = g_d3d11_device.context->Map(readable, 0, D3D11_MAP_READ, 0, out_mapped);
    }

    if (FAILED(result)) {
        KERROR("[d3d11] A %ux%u texture couldn't be read back: 0x%08X", width, height, (unsigned)result);
        D3d11Release(&readable);
    }

    return readable;
}

static bool D3d11ReadTextureData(const ReadTextureDataDescription& description) {
    u32 width, height, row_size;
    if (!TextureAreaToRead(&g_d3d11_resources->texture_pool, description, &width, &height, &row_size)) {
        return false;
    }

    D3d11Texture*            texture = g_d3d11_resources->texture_pool.Get(description.SrcTexture);
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    ID3D11Texture2D*         readable = D3d11CopyToReadable(texture->texture, (u32)description.OffsetX, (u32)description.OffsetY, width, height, &mapped);
    if (!readable) {
        return false;
    }

    // Rows can have padding at the end
    for (u32 row = 0; row < height; row++) {
        MemCpy((u8*)description.OutBuffer + (u64)row_size * row, (const u8*)mapped.pData + (u64)mapped.RowPitch * row, row_size);
    }

    g_d3d11_device.context->Unmap(readable, 0);
    readable->Release();
    return true;
}

static void D3d11DestroyTexture(Handle<Texture> handle) {
    g_d3d11_resources->texture_pool.MarkForDelete(handle);
}

static Texture* D3d11GetTextureMetadata(Handle<Texture> handle) {
    return g_d3d11_resources->texture_pool.GetAuxiliaryData(handle);
}

//
// Buffers
//

static Handle<Buffer> D3d11CreateBuffer(const BufferDescription& description) {
    // Uniform and storage buffers aren't supported yet
    u64 supported = BUFFER_USAGE_FLAGS_VERTEX_BUFFER | BUFFER_USAGE_FLAGS_INDEX_BUFFER | BUFFER_USAGE_FLAGS_TRANSFER_SRC | BUFFER_USAGE_FLAGS_TRANSFER_DST;
    if (description.UsageFlags & ~supported) {
        KERROR("[d3d11] %s can't be made: buffers here hold vertices, indices or data to upload, and nothing else", description.DebugName);
        return Handle<Buffer>::Invalid();
    }

    D3D11_BUFFER_DESC desc = {};
    desc.ByteWidth = (UINT)description.Size;
    desc.BindFlags |= (description.UsageFlags & BUFFER_USAGE_FLAGS_VERTEX_BUFFER) ? D3D11_BIND_VERTEX_BUFFER : 0;
    desc.BindFlags |= (description.UsageFlags & BUFFER_USAGE_FLAGS_INDEX_BUFFER) ? D3D11_BIND_INDEX_BUFFER : 0;
    if (!(description.MemoryPropertyFlags & MEMORY_PROPERTY_FLAGS_HOST_VISIBLE)) {
        desc.Usage = D3D11_USAGE_DEFAULT;
    } else if (desc.BindFlags) {
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    } else {
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE | D3D11_CPU_ACCESS_READ;
    }

    D3d11Buffer output = {.usage = desc.Usage};
    HRESULT     result = g_d3d11_device.device->CreateBuffer(&desc, nullptr, &output.buffer);
    if (FAILED(result)) {
        KERROR("[d3d11] %s, %llu bytes, couldn't be made: 0x%08X", description.DebugName, description.Size, (unsigned)result);
        return Handle<Buffer>::Invalid();
    }

    D3d11SetObjectName(output.buffer, description.DebugName);
    return g_d3d11_resources->buffer_pool.Insert({.size = description.Size}, output);
}

static void D3d11DestroyBuffer(Handle<Buffer> handle) {
    g_d3d11_resources->buffer_pool.MarkForDelete(handle);
}

// Unmaps every buffer that's mapped
// The GPU can't read a mapped buffer, so call this before any draw or copy that uses one
static void D3d11UnmapBuffers() {
    for (u32 i = 0; i < g_d3d11_resources->mapped_buffer_count; i++) {
        D3d11Buffer* buffer = g_d3d11_resources->buffer_pool.Get(g_d3d11_resources->mapped_buffers[i]);
        if (buffer) {
            g_d3d11_device.context->Unmap(buffer->buffer, 0);
            g_d3d11_resources->buffer_pool.GetAuxiliaryData(g_d3d11_resources->mapped_buffers[i])->ptr = nullptr;
        }
    }

    g_d3d11_resources->mapped_buffer_count = 0;

    // The addresses kept for frame memory don't work anymore either
    FrameMemoryAllocator* frame_memory = &g_d3d11_resources->frame_memory;
    for (u32 i = 0; i < KRAFT_FRAME_MEMORY_MAX_USAGES; i++) {
        frame_memory->slots[frame_memory->slot][i].data = nullptr;
    }
}

// Maps the buffer and returns its address, or null if that fails
// The address is only valid until the next draw or upload, which unmaps the buffer
static u8* D3d11GetBufferData(Handle<Buffer> handle) {
    D3d11Buffer* buffer = g_d3d11_resources->buffer_pool.Get(handle);
    Buffer*      metadata = g_d3d11_resources->buffer_pool.GetAuxiliaryData(handle);
    if (!buffer || metadata->ptr) {
        return buffer ? (u8*)metadata->ptr : nullptr;
    }

    if (g_d3d11_resources->mapped_buffer_count == KRAFT_D3D11_MAX_MAPPED_BUFFERS) {
        D3d11UnmapBuffers();
    }

    // WRITE_DISCARD gives new memory the first time in a frame, since the GPU may still be reading the last frame's
    // After that use WRITE_NO_OVERWRITE, because earlier draws this frame still need their data
    D3D11_MAP mode = D3D11_MAP_READ_WRITE;
    if (buffer->usage == D3D11_USAGE_DYNAMIC) {
        mode = buffer->mapped_frame == g_d3d11_resources->frame_number ? D3D11_MAP_WRITE_NO_OVERWRITE : D3D11_MAP_WRITE_DISCARD;
    }

    D3D11_MAPPED_SUBRESOURCE mapped = {};
    HRESULT                  result = g_d3d11_device.context->Map(buffer->buffer, 0, mode, 0, &mapped);
    if (FAILED(result)) {
        KERROR("[d3d11] A buffer of %llu bytes couldn't be mapped: 0x%08X", metadata->size, (unsigned)result);
        return nullptr;
    }

    buffer->mapped_frame = g_d3d11_resources->frame_number;
    metadata->ptr = mapped.pData;
    g_d3d11_resources->mapped_buffers[g_d3d11_resources->mapped_buffer_count++] = handle;
    return (u8*)mapped.pData;
}

static bool D3d11UploadBuffer(const UploadBufferDescription& description) {
    if (!UploadFits(&g_d3d11_resources->buffer_pool, description)) {
        return false;
    }

    D3d11Buffer* source = g_d3d11_resources->buffer_pool.Get(description.src_buffer);
    D3d11Buffer* destination = g_d3d11_resources->buffer_pool.Get(description.dst_buffer);
    D3d11UnmapBuffers();
    D3D11_BOX box = {(UINT)description.src_offset, 0, 0, (UINT)(description.src_offset + description.size), 1, 1};
    g_d3d11_device.context->CopySubresourceRegion(destination->buffer, 0, (UINT)description.dst_offset, 0, 0, source->buffer, 0, &box);
    return true;
}

static bool D3d11UploadTexture(Handle<Texture> texture, Handle<Buffer> buffer, u64 buffer_offset) {
    // Direct3D 11 can't copy from a buffer to a texture, so go through the CPU
    u8* data = D3d11GetBufferData(buffer);
    return data && D3d11WriteTexture(texture, data + buffer_offset, BytesAfter(&g_d3d11_resources->buffer_pool, buffer, buffer_offset));
}

static BufferView D3d11AllocateFrameMemory(u64 size, u64 alignment, u64 usage) {
    return FrameMemoryAllocate(&g_d3d11_resources->frame_memory, size, alignment, usage);
}

//
// Bind groups and pipelines
//

static Handle<BindGroup> D3d11CreateBindGroup(const BindGroupDescription& description) {
    if (description.entry_count > KRAFT_D3D11_MAX_BIND_GROUP_ENTRIES) {
        KERROR("[d3d11] %s can't be made: it has %u entries, and %d fit", description.debug_name, description.entry_count, KRAFT_D3D11_MAX_BIND_GROUP_ENTRIES);
        return Handle<BindGroup>::Invalid();
    }

    D3d11BindGroup output = {.entry_count = description.entry_count, .stages = (u64)description.stage_flags};
    for (u32 i = 0; i < description.entry_count; i++) {
        const BindGroupEntry* entry = &description.entries[i];
        bool                  has_texture = entry->type == ResourceType::CombinedTextureSampler || entry->type == ResourceType::Texture;
        bool                  has_sampler = entry->type == ResourceType::CombinedTextureSampler || entry->type == ResourceType::Sampler;
        D3d11Texture*         texture = has_texture ? g_d3d11_resources->texture_pool.Get(entry->texture) : nullptr;
        D3d11TextureSampler*  sampler = has_sampler ? g_d3d11_resources->texture_sampler_pool.Get(entry->sampler) : nullptr;
        if ((!has_texture && !has_sampler) || (has_texture && (!texture || !texture->view)) || (has_sampler && !sampler)) {
            KERROR("[d3d11] %s can't be made: binding %u isn't a texture shaders can read or a sampler", description.debug_name, entry->binding);
            return Handle<BindGroup>::Invalid();
        }

        output.entries[i] = {.slot = entry->binding, .view = texture ? texture->view : nullptr, .sampler = sampler ? sampler->sampler : nullptr};
    }

    for (u32 i = 0; i < output.entry_count; i++) {
        if (output.entries[i].view) {
            output.entries[i].view->AddRef();
        }

        if (output.entries[i].sampler) {
            output.entries[i].sampler->AddRef();
        }
    }

    return g_d3d11_resources->bind_group_pool.Insert({.set_index = description.set_index}, output);
}

static void D3d11DestroyBindGroup(Handle<BindGroup> handle) {
    g_d3d11_resources->bind_group_pool.MarkForDelete(handle);
}

static void D3d11ReleasePipeline(D3d11Pipeline* pipeline) {
    D3d11Release(&pipeline->vertex_shader);
    D3d11Release(&pipeline->pixel_shader);
    D3d11Release(&pipeline->input_layout);
    D3d11Release(&pipeline->blend);
    D3d11Release(&pipeline->rasterizer);
}

static Handle<Pipeline> D3d11CreatePipeline(const PipelineDescription& description) {
    if (!PipelineIsPortable(description)) {
        return Handle<Pipeline>::Invalid();
    }

    ID3D11Device* device = g_d3d11_device.device;
    D3d11Pipeline output = {.vertex_stride = description.vertex_stride};
    HRESULT       result = S_OK;
    for (u32 i = 0; i < description.stage_count && SUCCEEDED(result); i++) {
        const PipelineShaderStage* stage = &description.stages[i];
        if (stage->stage == SHADER_STAGE_FLAGS_VERTEX) {
            D3D11_INPUT_ELEMENT_DESC elements[D3D11_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT] = {};
            KASSERT(description.vertex_attribute_count <= KRAFT_C_ARRAY_SIZE(elements));
            output.vertex_key = MurmurHash64(stage->code, (int)stage->code_size, 0);
            for (u32 j = 0; j < description.vertex_attribute_count; j++) {
                const PipelineVertexAttribute* attribute = &description.vertex_attributes[j];
                elements[j] = {"ATTRIBUTE", attribute->location, ToD3d11Format(attribute->format), 0, attribute->offset, D3D11_INPUT_PER_VERTEX_DATA, 0};
                u32 parts[3] = {attribute->location, attribute->offset, (u32)attribute->format};
                output.vertex_key = MurmurHash64(parts, sizeof(parts), output.vertex_key);
            }

            // Share the vertex shader and input layout of a pipeline that has the same ones
            // Direct3D creates a new object even for the same shader, and switching between those would set it again
            g_d3d11_resources->pipeline_pool.ForEach([&](u16 index, D3d11Pipeline* pipeline, Pipeline* metadata) {
                if (!output.vertex_shader && pipeline->vertex_key == output.vertex_key && pipeline->vertex_shader) {
                    output.vertex_shader = pipeline->vertex_shader;
                    output.input_layout = pipeline->input_layout;
                    output.vertex_shader->AddRef();
                    if (output.input_layout) {
                        output.input_layout->AddRef();
                    }
                }
            });

            if (!output.vertex_shader) {
                result = device->CreateVertexShader(stage->code, stage->code_size, nullptr, &output.vertex_shader);
                // Naming an object twice is an error in the debug layer, so only the first pipeline names it
                D3d11SetObjectName(output.vertex_shader, description.debug_name);
                if (SUCCEEDED(result) && description.vertex_attribute_count > 0) {
                    // The layout is checked against the shader's inputs, so this needs the shader code too
                    result = device->CreateInputLayout(elements, description.vertex_attribute_count, stage->code, stage->code_size, &output.input_layout);
                }
            }
        } else if (stage->stage == SHADER_STAGE_FLAGS_FRAGMENT) {
            result = device->CreatePixelShader(stage->code, stage->code_size, nullptr, &output.pixel_shader);
        } else {
            result = E_INVALIDARG;
        }
    }

    D3D11_BLEND_DESC blend = {};
    blend.RenderTarget[0].BlendEnable = description.blend;
    blend.RenderTarget[0].SrcBlend = ToD3d11Blend(description.blend_state.src_color_blend_factor, false);
    blend.RenderTarget[0].DestBlend = ToD3d11Blend(description.blend_state.dst_color_blend_factor, false);
    blend.RenderTarget[0].BlendOp = ToD3d11BlendOp(description.blend_state.color_blend_op);
    blend.RenderTarget[0].SrcBlendAlpha = ToD3d11Blend(description.blend_state.src_alpha_blend_factor, true);
    blend.RenderTarget[0].DestBlendAlpha = ToD3d11Blend(description.blend_state.dst_alpha_blend_factor, true);
    blend.RenderTarget[0].BlendOpAlpha = ToD3d11BlendOp(description.blend_state.alpha_blend_op);
    blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    result = SUCCEEDED(result) ? device->CreateBlendState(&blend, &output.blend) : result;

    D3D11_RASTERIZER_DESC rasterizer = {};
    rasterizer.FillMode = description.polygon_mode == PolygonMode::Line ? D3D11_FILL_WIREFRAME : D3D11_FILL_SOLID;
    rasterizer.CullMode = description.cull_mode == CullModeFlags::None ? D3D11_CULL_NONE : (description.cull_mode == CullModeFlags::Front ? D3D11_CULL_FRONT : D3D11_CULL_BACK);
    rasterizer.FrontCounterClockwise = TRUE;
    rasterizer.DepthClipEnable = TRUE;
    rasterizer.ScissorEnable = TRUE;
    result = SUCCEEDED(result) ? device->CreateRasterizerState(&rasterizer, &output.rasterizer) : result;

    if (FAILED(result) || !output.vertex_shader) {
        KERROR("[d3d11] CreatePipeline: Making %s failed (0x%08X)", description.debug_name ? description.debug_name : "a pipeline", (unsigned)result);
        D3d11ReleasePipeline(&output);
        return Handle<Pipeline>::Invalid();
    }

    D3d11SetObjectName(output.pixel_shader, description.debug_name);
    return g_d3d11_resources->pipeline_pool.Insert({.set_count = description.set_count}, output);
}

static void D3d11DestroyPipeline(Handle<Pipeline> handle) {
    g_d3d11_resources->pipeline_pool.MarkForDelete(handle);
}

//
// Frames, and the ResourceManager itself
//

static void D3d11StartResourceFrame(u64 frame_slot) {
    g_d3d11_resources->frame_number++;
    FrameMemoryStartFrame(&g_d3d11_resources->frame_memory, frame_slot);
}

static void D3d11CleanupTexture(D3d11Texture* texture) {
    D3d11Release(&texture->view);
    D3d11Release(&texture->texture);
}

static void D3d11CleanupTextureSampler(D3d11TextureSampler* sampler) {
    D3d11Release(&sampler->sampler);
}

static void D3d11CleanupBuffer(D3d11Buffer* buffer) {
    D3d11Release(&buffer->buffer);
}

static void D3d11CleanupBindGroup(D3d11BindGroup* bind_group) {
    for (u32 i = 0; i < bind_group->entry_count; i++) {
        D3d11Release(&bind_group->entries[i].view);
        D3d11Release(&bind_group->entries[i].sampler);
    }
}

static void D3d11EndResourceFrame(u64 frame_number) {
    (void)frame_number;
    g_d3d11_resources->texture_pool.Cleanup(D3d11CleanupTexture);
    g_d3d11_resources->buffer_pool.Cleanup(D3d11CleanupBuffer);
    g_d3d11_resources->bind_group_pool.Cleanup(D3d11CleanupBindGroup);
    g_d3d11_resources->pipeline_pool.Cleanup(D3d11ReleasePipeline);
}

static void D3d11ClearResources() {
    D3d11UnmapBuffers();
    g_d3d11_resources->bind_group_pool.CleanupAll(D3d11CleanupBindGroup);
    g_d3d11_resources->texture_pool.CleanupAll(D3d11CleanupTexture);
    g_d3d11_resources->texture_sampler_pool.CleanupAll(D3d11CleanupTextureSampler);
    g_d3d11_resources->buffer_pool.CleanupAll(D3d11CleanupBuffer);
    g_d3d11_resources->pipeline_pool.CleanupAll(D3d11ReleasePipeline);
}

static struct ResourceManager* D3d11CreateResourceManager(ArenaAllocator* arena, u32 texture_capacity) {
    g_d3d11_resources = ArenaPush(arena, D3d11ResourceManagerState);
    g_d3d11_resources->texture_pool.Grow((u16)texture_capacity);
    g_d3d11_resources->texture_sampler_pool.Grow(4);
    g_d3d11_resources->buffer_pool.Grow(64);
    g_d3d11_resources->bind_group_pool.Grow(128);
    g_d3d11_resources->pipeline_pool.Grow(16);

    struct ResourceManager* api = ArenaPush(arena, struct ResourceManager);
    api->Clear = D3d11ClearResources;
    api->CreateTexture = D3d11CreateTexture;
    api->CreateTextureSampler = D3d11CreateTextureSampler;
    api->CreateBuffer = D3d11CreateBuffer;
    api->CreateBindGroup = D3d11CreateBindGroup;
    api->CreatePipeline = D3d11CreatePipeline;
    api->DestroyTexture = D3d11DestroyTexture;
    api->DestroyBuffer = D3d11DestroyBuffer;
    api->DestroyBindGroup = D3d11DestroyBindGroup;
    api->DestroyPipeline = D3d11DestroyPipeline;
    api->GetBufferData = D3d11GetBufferData;
    api->AllocateFrameMemory = D3d11AllocateFrameMemory;
    api->UploadTexture = D3d11UploadTexture;
    api->WriteTexture = D3d11WriteTexture;
    api->UploadBuffer = D3d11UploadBuffer;
    api->ReadTextureData = D3d11ReadTextureData;
    api->GetTextureMetadata = D3d11GetTextureMetadata;
    api->StartFrame = D3d11StartResourceFrame;
    api->EndFrame = D3d11EndResourceFrame;
    return api;
}

static void D3d11DestroyResourceManager() {
    D3d11ClearResources();
    g_d3d11_resources->texture_pool.Destroy();
    g_d3d11_resources->texture_sampler_pool.Destroy();
    g_d3d11_resources->buffer_pool.Destroy();
    g_d3d11_resources->bind_group_pool.Destroy();
    g_d3d11_resources->pipeline_pool.Destroy();
    g_d3d11_resources = nullptr;
}

} // namespace kraft::r
