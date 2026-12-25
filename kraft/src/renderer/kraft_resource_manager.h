#pragma once

#include <core/kraft_core.h>

namespace kraft {
struct Texture;
struct TextureSampler;
} // namespace kraft

namespace kraft::r {

template <typename T> struct Handle;
struct Buffer;
struct ShaderEffect;
struct RenderPass;
struct CommandBuffer;
struct CommandPool;
struct PhysicalDeviceFormatSpecs;
struct BufferView;
struct PipelineDescription;
struct UploadBufferDescription;
struct ReadTextureDataDescription;
struct TextureDescription;
struct TextureSamplerDescription;
struct BufferDescription;
struct RenderPassDescription;
struct CommandBufferDescription;
struct CommandPoolDescription;
struct BindGroup;
struct BindGroupDescription;
struct BindGroupEntry;
struct Pipeline;

struct ResourceManager
{
    void (*Clear)();

    // Creation apis
    Handle<Texture> (*CreateTexture)(const TextureDescription& description) = 0;
    Handle<TextureSampler> (*CreateTextureSampler)(const TextureSamplerDescription& description) = 0;
    Handle<Buffer> (*CreateBuffer)(const BufferDescription& description) = 0;
    // Vulkan only: render passes, command buffers, command pools and GetBufferDeviceAddress are null on the other APIs
    Handle<RenderPass> (*CreateRenderPass)(const RenderPassDescription& description) = 0;
    Handle<CommandBuffer> (*CreateCommandBuffer)(const CommandBufferDescription& description) = 0;
    Handle<CommandPool> (*CreateCommandPool)(const CommandPoolDescription& description) = 0;
    Handle<BindGroup> (*CreateBindGroup)(const BindGroupDescription& description) = 0;
    Handle<Pipeline> (*CreatePipeline)(const PipelineDescription& description) = 0;
    // virtual Handle<ShaderEffect> CreateShaderEffect(ShaderEffectDescription description) = 0;

    // Destruction apis
    void (*DestroyTexture)(Handle<Texture> handle) = 0;
    // We don't want to allow sampler deletion
    // void (*DestroyTextureSampler)(Handle<TextureSampler> handle) = 0;
    void (*DestroyBuffer)(Handle<Buffer> handle) = 0;
    void (*DestroyRenderPass)(Handle<RenderPass> handle) = 0;
    void (*DestroyCommandBuffer)(Handle<CommandBuffer> handle);
    void (*DestroyCommandPool)(Handle<CommandPool> handle) = 0;
    void (*DestroyBindGroup)(Handle<BindGroup> handle) = 0;
    void (*DestroyPipeline)(Handle<Pipeline> handle) = 0;

    // Points slots of a bindless group at other resources, or fills empty ones; Vulkan only
    // Slots the GPU may be reading have to stay as they are
    void (*UpdateBindGroup)(Handle<BindGroup> bind_group, const BindGroupEntry* entries, u32 entry_count) = 0;

    // Access apis
    // Returns how many samplers there are, up to max_count, and fills out_samplers with them, ordered by index; Vulkan only
    u32 (*GetTextureSamplers)(Handle<TextureSampler>* out_samplers, u32 max_count) = 0;
    u8* (*GetBufferData)(Handle<Buffer> buffer) = 0;
    u64 (*GetBufferDeviceAddress)(Handle<Buffer> buffer) = 0;

    // Gives out memory the GPU reads only this frame, such as vertices rebuilt every frame; no need to free it
    // Write to BufferView::Ptr before the next draw; the memory is reused when this frame slot comes around again
    // Returns an empty BufferView if there's no room for another block
    BufferView (*AllocateFrameMemory)(u64 size, u64 alignment, u64 usage) = 0;

    // Creates a temp buffer from the frame memory
    // Fill it, then pass it to UploadBuffer or UploadTexture as the source
    BufferView CreateTempBuffer(u64 size);

    // Uploads data from the `Buffer` to the `Texture`
    // From buffer_offset on, the buffer has to hold the whole texture, packed as WriteTexture wants it
    // Returns false if it doesn't, or if a handle isn't valid
    // A temp buffer is part of a bigger one, so one made too small for the texture may not be noticed
    bool (*UploadTexture)(Handle<Texture> texture, Handle<Buffer> buffer, u64 buffer_offset) = 0;

    // Writes to an already created texture on the GPU
    // `pixels` has to hold the whole texture: width * height * Format::PixelSize bytes, row by row from the top with no gaps
    // `size` is how many bytes `pixels` holds; if that's less than the whole texture, nothing is written
    // Null pixels fill the texture with zeros, whatever `size` is
    // The pixels are copied, so they can be freed once this returns
    // Returns false if `size` is too small, the handle isn't valid or the upload fails
    bool (*WriteTexture)(Handle<Texture> texture, const void* pixels, u64 size) = 0;

    // Uploads raw buffer data to the GPU
    // `size` bytes have to fit in both buffers after their offsets
    // Returns false without copying anything if they don't, or if a handle isn't valid
    bool (*UploadBuffer)(const UploadBufferDescription& description) = 0;

    // Reads a texture's pixels back into OutBuffer; waits for the GPU
    // The pixels are in the texture's format, top row first
    // Returns false if OutBuffer is too small or the texture can't be read
    bool (*ReadTextureData)(const ReadTextureDataDescription& description) = 0;

    // Null if the handle isn't valid
    // Don't keep the pointers: making another texture or render pass can move what they point to
    Texture* (*GetTextureMetadata)(Handle<Texture> handle) = 0;
    RenderPass* (*GetRenderPassMetadata)(Handle<RenderPass> handle) = 0;

    // Starts a frame slot, so the memory AllocateFrameMemory gave out the last time it was used can be reused
    // Also frees what was destroyed long enough ago that no frame in flight still uses it
    // Call once the GPU is done with the slot's last frame; GraphicsDevice::BeginFrame already does
    void (*StartFrame)(u64 frame_slot) = 0;

    void                             SetPhysicalDeviceFormatSpecs(const PhysicalDeviceFormatSpecs& specifications);
    const PhysicalDeviceFormatSpecs& GetPhysicalDeviceFormatSpecs() const;
};

extern struct ResourceManager* ResourceManager;

}; // namespace kraft::r