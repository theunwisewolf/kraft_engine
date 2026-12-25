#pragma once

#include <renderer/vulkan/kraft_vulkan_device.cpp>

namespace kraft::r {

//
// Resources
//

struct VulkanTexture
{
    u32            width;
    u32            height;
    VkImage        image;
    VkImageView    view;
    VkDeviceMemory memory;

    VulkanTexture() : width(0), height(0), image(0), view(0), memory(0) {}
};

struct VulkanTextureSampler
{
    VkSampler sampler;
};

struct VulkanBuffer
{
    VkBuffer              handle;
    u64                   size;
    VkDeviceMemory        memory;
    VkBufferUsageFlags    usage_flags;
    bool                  is_locked;
    i32                   memory_index;
    VkMemoryPropertyFlags memory_property_flags;
    VkDeviceAddress       device_address = 0; // Only set if buffer usage was BUFFER_USAGE_FLAGS_SHADER_DEVICE_ADDRESS
};

struct VulkanCommandBuffer
{
    VkCommandBuffer resource;
    VkCommandPool   pool;
};

struct VulkanCommandPool
{
    VkCommandPool resource;
};

enum VulkanRenderPassState
{
    VULKAN_RENDER_PASS_STATE_NOT_ALLOCATED,
    VULKAN_RENDER_PASS_STATE_READY,
    VULKAN_RENDER_PASS_STATE_RECORDING,
    VULKAN_RENDER_PASS_STATE_IN_RENDER_PASS,
    VULKAN_RENDER_PASS_STATE_RECORDING_ENDED,
    VULKAN_RENDER_PASS_STATE_SUBMITTED,
};

struct VulkanFramebuffer
{
    VkFramebuffer handle;
    u32           width;
    u32           height;
    u32           attachment_count;
    VkImageView*  attachments;
};

struct VulkanRenderPass
{
    VkRenderPass          handle;
    Vec4f                 rect;
    Vec4f                 color;
    f32                   depth;
    u32                   stencil;
    VulkanRenderPassState state;
    VulkanFramebuffer     framebuffer;
};

struct VulkanBindGroup
{
    VkDescriptorSet       set;
    VkDescriptorSetLayout layout;
    // The pool the set has to be freed to
    VkDescriptorPool      pool;
    // A bindless set has a pool to itself, which is destroyed with it
    bool                  owns_pool;
    u32                   set_index;
};

struct VulkanPipeline
{
    VkPipeline            pipeline;
    VkPipelineLayout      layout;
    VkDescriptorSetLayout set_layouts[KRAFT_RENDERER_MAX_SETS];
    u32                   set_count;
    VkShaderStageFlags    push_constant_stages;
};

union VulkanDescriptorInfo
{
    VkDescriptorImageInfo  image;
    VkDescriptorBufferInfo buffer;
};

// A new pool is made each time the last one is full
#define KRAFT_VULKAN_MAX_DESCRIPTOR_POOLS 16

//
// Resource manager state
//

struct VulkanResourceManagerState
{
    Pool<VulkanTexture, Texture>               texture_pool;
    Pool<VulkanTextureSampler, TextureSampler> texture_sampler_pool;
    Pool<VulkanBuffer, Buffer>                 buffer_pool;
    Pool<VulkanRenderPass, RenderPass>         render_pass_pool;
    Pool<VulkanCommandBuffer, CommandBuffer>   cmd_buffer_pool;
    Pool<VulkanCommandPool, CommandPool>       cmd_pool_pool;
    Pool<VulkanBindGroup, BindGroup>           bind_group_pool;
    Pool<VulkanPipeline, Pipeline>             pipeline_pool;
    // Sets are allocated from the last one
    VkDescriptorPool                           descriptor_pools[KRAFT_VULKAN_MAX_DESCRIPTOR_POOLS];
    u32                                        descriptor_pool_count;
    FrameMemoryAllocator                       frame_memory;
};

struct VulkanResourceManagerApi
{
    static VulkanTexture*        GetTexture(Handle<Texture> handle);
    static VulkanTextureSampler* GetTextureSampler(Handle<TextureSampler> handle);
    static VulkanBuffer*         GetBuffer(Handle<Buffer> handle);
    static VulkanRenderPass*     GetRenderPass(Handle<RenderPass> handle);
    static VulkanCommandBuffer*  GetCommandBuffer(Handle<CommandBuffer> handle);
    static VulkanCommandPool*    GetCommandPool(Handle<CommandPool> handle);
    static VulkanBindGroup*      GetBindGroup(Handle<BindGroup> handle);
    static VulkanPipeline*       GetPipeline(Handle<Pipeline> handle);

    // Returns the VkDeviceAddress for a buffer created with BUFFER_USAGE_FLAGS_SHADER_DEVICE_ADDRESS
    static VkDeviceAddress GetBufferDeviceAddress(Handle<Buffer> handle);
};

//
// Conversions to Vulkan values
//

static inline VkFormat ToVulkanFormat(ShaderDataType format) {
    static VkFormat mapping[ShaderDataType::Count] = {
        VK_FORMAT_R32_SFLOAT,
        VK_FORMAT_R32G32_SFLOAT,
        VK_FORMAT_R32G32B32_SFLOAT,
        VK_FORMAT_R32G32B32A32_SFLOAT,
        VK_FORMAT_R32G32B32A32_SFLOAT,
        VK_FORMAT_R8_SINT,
        VK_FORMAT_R8G8B8A8_SNORM,
        VK_FORMAT_R8_UINT,
        VK_FORMAT_R8G8B8A8_UINT,
        VK_FORMAT_R16G16_SINT,
        VK_FORMAT_R16G16_SNORM,
        VK_FORMAT_R16G16B16A16_SINT,
        VK_FORMAT_R16G16B16A16_SNORM,
        VK_FORMAT_R32_UINT,
        VK_FORMAT_R32G32_UINT,
        VK_FORMAT_R32G32B32A32_UINT
    };

    return mapping[format.UnderlyingType];
}

static inline VkComponentSwizzle ToVulkanComponentSwizzle(TextureSwizzle::Enum value) {
    static VkComponentSwizzle mapping[TextureSwizzle::Count] = {
        VK_COMPONENT_SWIZZLE_IDENTITY,
        VK_COMPONENT_SWIZZLE_ZERO,
        VK_COMPONENT_SWIZZLE_ONE,
        VK_COMPONENT_SWIZZLE_R,
        VK_COMPONENT_SWIZZLE_G,
        VK_COMPONENT_SWIZZLE_B,
        VK_COMPONENT_SWIZZLE_A,
    };

    return mapping[value];
}

static inline VkFormat ToVulkanFormat(Format::Enum format) {
    static VkFormat mapping[Format::Count] = {
        // Color formats
        VK_FORMAT_R8_UNORM,
        VK_FORMAT_R32_SFLOAT,
        VK_FORMAT_R8G8B8A8_UNORM,
        VK_FORMAT_R8G8B8_UNORM,
        VK_FORMAT_B8G8R8A8_UNORM,
        VK_FORMAT_B8G8R8_UNORM,

        // Depth-Stencil formats
        VK_FORMAT_D16_UNORM,
        VK_FORMAT_D32_SFLOAT,
        VK_FORMAT_D16_UNORM_S8_UINT,
        VK_FORMAT_D24_UNORM_S8_UINT,
        VK_FORMAT_D32_SFLOAT_S8_UINT,
    };

    return mapping[format];
}

// Converts a Vulkan format, or returns Format::Count if kraft has no matching one
static inline Format::Enum FromVulkanFormat(VkFormat vulkan_format) {
    for (u32 i = 0; i < Format::Count; i++) {
        if (ToVulkanFormat((Format::Enum)i) == vulkan_format) {
            return (Format::Enum)i;
        }
    }

    return Format::Count;
}

static inline VkShaderStageFlagBits ToVulkanShaderStageFlagBits(ShaderStageFlags value) {
    if (value & ShaderStageFlags::SHADER_STAGE_FLAGS_VERTEX)
        return VK_SHADER_STAGE_VERTEX_BIT;
    if (value & ShaderStageFlags::SHADER_STAGE_FLAGS_FRAGMENT)
        return VK_SHADER_STAGE_FRAGMENT_BIT;
    if (value & ShaderStageFlags::SHADER_STAGE_FLAGS_COMPUTE)
        return VK_SHADER_STAGE_COMPUTE_BIT;
    if (value & ShaderStageFlags::SHADER_STAGE_FLAGS_GEOMETRY)
        return VK_SHADER_STAGE_GEOMETRY_BIT;
    if (value & ShaderStageFlags::SHADER_STAGE_FLAGS_ALL)
        return VK_SHADER_STAGE_ALL;

    KASSERTM(false, "Invalid shader stage");
    return VkShaderStageFlagBits(0);
}

static inline VkShaderStageFlags ToVulkanShaderStageFlags(u64 flags) {
    if (flags & SHADER_STAGE_FLAGS_ALL)
        return VK_SHADER_STAGE_ALL;

    VkShaderStageFlags result = 0;
    result |= (flags & SHADER_STAGE_FLAGS_VERTEX) ? VK_SHADER_STAGE_VERTEX_BIT : 0;
    result |= (flags & SHADER_STAGE_FLAGS_GEOMETRY) ? VK_SHADER_STAGE_GEOMETRY_BIT : 0;
    result |= (flags & SHADER_STAGE_FLAGS_FRAGMENT) ? VK_SHADER_STAGE_FRAGMENT_BIT : 0;
    result |= (flags & SHADER_STAGE_FLAGS_COMPUTE) ? VK_SHADER_STAGE_COMPUTE_BIT : 0;

    return result;
}

static inline VkDescriptorType ToVulkanResourceType(ResourceType::Enum value) {
    // ConstantBuffer is push constants, which don't use descriptors
    static VkDescriptorType mapping[ResourceType::Count] = {
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        VK_DESCRIPTOR_TYPE_MAX_ENUM,
        VK_DESCRIPTOR_TYPE_SAMPLER,
        VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
    };

    return mapping[value];
}

static inline VkPolygonMode ToVulkanPolygonMode(PolygonMode::Enum value) {
    static VkPolygonMode mapping[PolygonMode::Count] = {VK_POLYGON_MODE_FILL, VK_POLYGON_MODE_LINE, VK_POLYGON_MODE_POINT};

    return mapping[value];
}

static inline VkBlendFactor ToVulkanBlendFactor(BlendFactor::Enum value) {
    static VkBlendFactor mapping[BlendFactor::Count] = {
        VK_BLEND_FACTOR_ZERO,
        VK_BLEND_FACTOR_ONE,
        VK_BLEND_FACTOR_SRC_COLOR,
        VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR,
        VK_BLEND_FACTOR_DST_COLOR,
        VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR,
        VK_BLEND_FACTOR_SRC_ALPHA,
        VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        VK_BLEND_FACTOR_DST_ALPHA,
        VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA
    };

    return mapping[value];
}

static inline VkBlendOp ToVulkanBlendOp(BlendOp::Enum value) {
    static VkBlendOp mapping[BlendOp::Count] = {VK_BLEND_OP_ADD, VK_BLEND_OP_SUBTRACT, VK_BLEND_OP_REVERSE_SUBTRACT, VK_BLEND_OP_MIN, VK_BLEND_OP_MAX};

    return mapping[value];
}

static inline VkCullModeFlagBits ToVulkanCullModeFlagBits(CullModeFlags::Enum value) {
    static VkCullModeFlagBits mapping[CullModeFlags::Count] = {
        VK_CULL_MODE_NONE,
        VK_CULL_MODE_FRONT_BIT,
        VK_CULL_MODE_BACK_BIT,
        VK_CULL_MODE_FRONT_AND_BACK,
    };

    return mapping[value];
}

static inline VkCompareOp ToVulkanCompareOp(CompareOp::Enum value) {
    static VkCompareOp mapping[CompareOp::Count] = {
        VK_COMPARE_OP_NEVER, VK_COMPARE_OP_LESS, VK_COMPARE_OP_EQUAL, VK_COMPARE_OP_LESS_OR_EQUAL, VK_COMPARE_OP_GREATER, VK_COMPARE_OP_NOT_EQUAL, VK_COMPARE_OP_GREATER_OR_EQUAL, VK_COMPARE_OP_ALWAYS
    };

    return mapping[value];
}

// VkImageUsageFlagBits ToVulkanImageUsageFlagBits(TextureUsageFlags::Enum Value)
// {
//     static VkImageUsageFlagBits Mapping[TextureUsageFlags::Count] =
//     {
//         VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
//         VK_IMAGE_USAGE_TRANSFER_DST_BIT,
//         VK_IMAGE_USAGE_SAMPLED_BIT,
//         VK_IMAGE_USAGE_STORAGE_BIT,
//         VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
//         VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
//     };

//     return Mapping[Value];
// }

static inline VkImageUsageFlags ToVulkanImageUsageFlags(u64 flags) {
    VkImageUsageFlags result = 0;

    result |= (flags & TEXTURE_USAGE_FLAGS_TRANSFER_SRC) ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0;
    result |= (flags & TEXTURE_USAGE_FLAGS_TRANSFER_DST) ? VK_IMAGE_USAGE_TRANSFER_DST_BIT : 0;
    result |= (flags & TEXTURE_USAGE_FLAGS_SAMPLED) ? VK_IMAGE_USAGE_SAMPLED_BIT : 0;
    result |= (flags & TEXTURE_USAGE_FLAGS_STORAGE) ? VK_IMAGE_USAGE_STORAGE_BIT : 0;
    result |= (flags & TEXTURE_USAGE_FLAGS_COLOR_ATTACHMENT) ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0;
    result |= (flags & TEXTURE_USAGE_FLAGS_DEPTH_STENCIL_ATTACHMENT) ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : 0;
    result |= (flags & TEXTURE_USAGE_FLAGS_TRANSIENT_ATTACHMENT) ? VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT : 0;

    return result;
}

static inline VkImageTiling ToVulkanImageTiling(TextureTiling::Enum value) {
    static VkImageTiling mapping[TextureTiling::Count] = {VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_TILING_LINEAR};

    return mapping[value];
}

static inline VkImageType ToVulkanImageType(TextureType::Enum value) {
    static VkImageType mapping[TextureType::Count] = {VK_IMAGE_TYPE_1D, VK_IMAGE_TYPE_2D, VK_IMAGE_TYPE_3D};

    return mapping[value];
}

static inline VkFilter ToVulkanFilter(TextureFilter::Enum value) {
    static VkFilter mapping[] = {
        VK_FILTER_NEAREST,
        VK_FILTER_LINEAR,
    };

    return mapping[value];
}

static inline VkSamplerAddressMode ToVulkanSamplerAddressMode(TextureWrapMode::Enum value) {
    static VkSamplerAddressMode mapping[] = {
        VK_SAMPLER_ADDRESS_MODE_REPEAT,
        VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT,
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
    };

    return mapping[value];
}

static inline VkSampleCountFlagBits ToVulkanSampleCountFlagBits(TextureSampleCountFlags value) {
    if (value & TextureSampleCountFlags::TEXTURE_SAMPLE_COUNT_FLAGS_1) {
        return VK_SAMPLE_COUNT_1_BIT;
    }

    if (value & TextureSampleCountFlags::TEXTURE_SAMPLE_COUNT_FLAGS_2) {
        return VK_SAMPLE_COUNT_2_BIT;
    }

    if (value & TextureSampleCountFlags::TEXTURE_SAMPLE_COUNT_FLAGS_4) {
        return VK_SAMPLE_COUNT_4_BIT;
    }

    if (value & TextureSampleCountFlags::TEXTURE_SAMPLE_COUNT_FLAGS_8) {
        return VK_SAMPLE_COUNT_8_BIT;
    }

    if (value & TextureSampleCountFlags::TEXTURE_SAMPLE_COUNT_FLAGS_16) {
        return VK_SAMPLE_COUNT_16_BIT;
    }

    if (value & TextureSampleCountFlags::TEXTURE_SAMPLE_COUNT_FLAGS_32) {
        return VK_SAMPLE_COUNT_32_BIT;
    }

    if (value & TextureSampleCountFlags::TEXTURE_SAMPLE_COUNT_FLAGS_64) {
        return VK_SAMPLE_COUNT_64_BIT;
    }

    KASSERTM(false, "Invalid sample count");
    return VkSampleCountFlagBits(0);
}

static inline VkSamplerMipmapMode ToVulkanSamplerMipMapMode(TextureMipMapMode::Enum value) {
    static VkSamplerMipmapMode mapping[] = {
        VK_SAMPLER_MIPMAP_MODE_NEAREST,
        VK_SAMPLER_MIPMAP_MODE_LINEAR,
    };

    return mapping[value];
}

static inline VkSharingMode ToVulkanSharingMode(SharingMode::Enum value) {
    static VkSharingMode mapping[SharingMode::Count] = {
        VK_SHARING_MODE_EXCLUSIVE,
        VK_SHARING_MODE_CONCURRENT,
    };

    return mapping[value];
}

// VkBufferUsageFlagBits ToVulkanBufferUsageFlagBits(BufferUsageFlags::Enum Value)
// {
//     static VkBufferUsageFlagBits Mapping[BufferUsageFlags::Count] =
//     {
//         VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
//         VK_BUFFER_USAGE_TRANSFER_DST_BIT,
//         VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT,
//         VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT,
//         VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
//         VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
//         VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
//         VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
//         VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT
//     };

//     return Mapping[Value];
// }

static inline VkBufferUsageFlags ToVulkanBufferUsage(u64 flags) {
    VkBufferUsageFlags result = 0;

    result |= (flags & BUFFER_USAGE_FLAGS_TRANSFER_SRC) ? VK_BUFFER_USAGE_TRANSFER_SRC_BIT : 0;
    result |= (flags & BUFFER_USAGE_FLAGS_TRANSFER_DST) ? VK_BUFFER_USAGE_TRANSFER_DST_BIT : 0;
    result |= (flags & BUFFER_USAGE_FLAGS_UNIFORM_TEXEL_BUFFER) ? VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT : 0;
    result |= (flags & BUFFER_USAGE_FLAGS_STORAGE_TEXEL_BUFFER) ? VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT : 0;
    result |= (flags & BUFFER_USAGE_FLAGS_UNIFORM_BUFFER) ? VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT : 0;
    result |= (flags & BUFFER_USAGE_FLAGS_STORAGE_BUFFER) ? VK_BUFFER_USAGE_STORAGE_BUFFER_BIT : 0;
    result |= (flags & BUFFER_USAGE_FLAGS_INDEX_BUFFER) ? VK_BUFFER_USAGE_INDEX_BUFFER_BIT : 0;
    result |= (flags & BUFFER_USAGE_FLAGS_VERTEX_BUFFER) ? VK_BUFFER_USAGE_VERTEX_BUFFER_BIT : 0;
    result |= (flags & BUFFER_USAGE_FLAGS_INDIRECT_BUFFER) ? VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT : 0;
    result |= (flags & BUFFER_USAGE_FLAGS_SHADER_DEVICE_ADDRESS) ? VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT : 0;

    return result;
}

// VkMemoryPropertyFlagBits ToVulkanMemoryPropertyFlagBits(MemoryPropertyFlags::Enum Value)
// {
//     static VkMemoryPropertyFlagBits Mapping[MemoryPropertyFlags::Count] =
//     {
//         VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
//         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
//         VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
//         VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
//     };

//     return Mapping[Value];
// }

static inline VkMemoryPropertyFlags ToVulkanMemoryPropertyFlags(u64 flags) {
    VkMemoryPropertyFlags result = 0;

    result |= (flags & MEMORY_PROPERTY_FLAGS_DEVICE_LOCAL) ? VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT : 0;
    result |= (flags & MEMORY_PROPERTY_FLAGS_HOST_VISIBLE) ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT : 0;
    result |= (flags & MEMORY_PROPERTY_FLAGS_HOST_COHERENT) ? VK_MEMORY_PROPERTY_HOST_COHERENT_BIT : 0;
    result |= (flags & MEMORY_PROPERTY_FLAGS_HOST_CACHED) ? VK_MEMORY_PROPERTY_HOST_CACHED_BIT : 0;

    return result;
}

static inline VkMemoryAllocateFlags ToVulkanMemoryAllocateFlags(u64 flags) {
    return VkMemoryPropertyFlags(flags);
}

static inline VkAttachmentLoadOp ToVulkanAttachmentLoadOp(LoadOp::Enum value) {
    static VkAttachmentLoadOp mapping[] = {
        VkAttachmentLoadOp::VK_ATTACHMENT_LOAD_OP_LOAD,
        VkAttachmentLoadOp::VK_ATTACHMENT_LOAD_OP_CLEAR,
        VkAttachmentLoadOp::VK_ATTACHMENT_LOAD_OP_DONT_CARE,
    };

    return mapping[value];
}

static inline VkAttachmentStoreOp ToVulkanAttachmentStoreOp(StoreOp::Enum value) {
    static VkAttachmentStoreOp mapping[] = {
        VkAttachmentStoreOp::VK_ATTACHMENT_STORE_OP_STORE,
        VkAttachmentStoreOp::VK_ATTACHMENT_STORE_OP_DONT_CARE,
    };

    return mapping[value];
}

static inline VkImageLayout ToVulkanImageLayout(TextureLayout::Enum value) {
    static VkImageLayout mapping[] = {
        VkImageLayout::VK_IMAGE_LAYOUT_UNDEFINED,
        VkImageLayout::VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VkImageLayout::VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        VkImageLayout::VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
        VkImageLayout::VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VkImageLayout::VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
    };

    return mapping[value];
}

static inline VkCommandPoolCreateFlags ToVulkanCommandPoolCreateFlags(i32 flags) {
    VkCommandPoolCreateFlags result = 0;
    result |= (flags & COMMAND_POOL_CREATE_FLAGS_TRANSIENT_BIT) ? VK_COMMAND_POOL_CREATE_TRANSIENT_BIT : 0;
    result |= (flags & COMMAND_POOL_CREATE_FLAGS_RESET_COMMAND_BUFFER_BIT) ? VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT : 0;
    result |= (flags & COMMAND_POOL_CREATE_FLAGS_PROTECTED_BIT) ? VK_COMMAND_POOL_CREATE_PROTECTED_BIT : 0;

    return result;
}

//
// Images
//

struct VulkanImageBarrierDescription
{
    VkPipelineStageFlags2 src_stage_mask;
    VkPipelineStageFlags2 dst_stage_mask;
    VkAccessFlags2        src_access_mask;
    VkAccessFlags2        dst_access_mask;
    VkImageLayout         old_layout;
    VkImageLayout         new_layout;
    VkImageAspectFlags    aspect_mask;
    u32                   base_mip_level;
    u32                   level_count;
};

// Records an image barrier that covers every array layer; needs synchronization2
static void VulkanImageBarrier(VkCommandBuffer command_buffer, VkImage image, VkDependencyFlags dependency_flags, const VulkanImageBarrierDescription& description) {
    VkImageMemoryBarrier2 barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    barrier.srcStageMask = description.src_stage_mask;
    barrier.dstStageMask = description.dst_stage_mask;
    barrier.srcAccessMask = description.src_access_mask;
    barrier.dstAccessMask = description.dst_access_mask;
    barrier.oldLayout = description.old_layout;
    barrier.newLayout = description.new_layout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = description.aspect_mask;
    barrier.subresourceRange.baseMipLevel = description.base_mip_level;
    barrier.subresourceRange.levelCount = description.level_count;
    barrier.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;

    VkDependencyInfo dependency_info = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency_info.dependencyFlags = dependency_flags;
    dependency_info.imageMemoryBarrierCount = 1;
    dependency_info.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(command_buffer, &dependency_info);
}

static void
VulkanMemoryBarrier(VkCommandBuffer command_buffer, VkPipelineStageFlags2 src_stage_mask, VkAccessFlags2 src_access_mask, VkPipelineStageFlags2 dst_stage_mask, VkAccessFlags2 dst_access_mask) {
    VkMemoryBarrier2 barrier = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    barrier.srcStageMask = src_stage_mask;
    barrier.srcAccessMask = src_access_mask;
    barrier.dstStageMask = dst_stage_mask;
    barrier.dstAccessMask = dst_access_mask;

    VkDependencyInfo dependency_info = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency_info.memoryBarrierCount = 1;
    dependency_info.pMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(command_buffer, &dependency_info);
}

// Records a layout change for a texture upload or read; only covers the first mip level
static void VulkanTransitionImageLayout(Handle<CommandBuffer> command_buffer, Handle<Texture> texture, VkImageLayout old_layout, VkImageLayout new_layout) {
    VulkanImageBarrierDescription description = {
        .old_layout = old_layout,
        .new_layout = new_layout,
        .aspect_mask = VK_IMAGE_ASPECT_COLOR_BIT,
        .base_mip_level = 0,
        .level_count = 1,
    };

    if (old_layout == VK_IMAGE_LAYOUT_UNDEFINED && new_layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
        // Earlier frames may still be reading the image
        description.src_stage_mask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        description.src_access_mask = 0;
        description.dst_stage_mask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        description.dst_access_mask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    } else if (old_layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && new_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        description.src_stage_mask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        description.src_access_mask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        description.dst_stage_mask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        description.dst_access_mask = VK_ACCESS_2_SHADER_READ_BIT;
    } else if (old_layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL && new_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        description.src_stage_mask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        description.src_access_mask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        description.dst_stage_mask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        description.dst_access_mask = VK_ACCESS_2_SHADER_READ_BIT;
    } else if (old_layout == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL && new_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        description.src_stage_mask = VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
        description.src_access_mask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        description.dst_stage_mask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        description.dst_access_mask = VK_ACCESS_2_SHADER_READ_BIT;
    } else if (old_layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL && new_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        description.src_stage_mask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        description.src_access_mask = VK_ACCESS_2_TRANSFER_READ_BIT;
        description.dst_stage_mask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        description.dst_access_mask = VK_ACCESS_2_SHADER_READ_BIT;
    } else if (old_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && new_layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) {
        description.src_stage_mask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        description.src_access_mask = VK_ACCESS_2_MEMORY_WRITE_BIT;
        description.dst_stage_mask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        description.dst_access_mask = VK_ACCESS_2_TRANSFER_READ_BIT;
    } else {
        KASSERTM(false, "Transition not supported");
        return;
    }

    VulkanImageBarrier(VulkanResourceManagerApi::GetCommandBuffer(command_buffer)->resource, VulkanResourceManagerApi::GetTexture(texture)->image, 0, description);
}

//
// Command buffers
//

// Submits the command buffer to the graphics queue and waits until the queue is idle; doesn't free the command buffer
static void VulkanEndAndSubmitSingleUseCommandBuffer(Handle<CommandBuffer> handle) {
    VkQueue              queue = g_vulkan_device.logical_device.graphics_queue;
    VulkanCommandBuffer* buffer = VulkanResourceManagerApi::GetCommandBuffer(handle);
    KRAFT_VK_CHECK(vkEndCommandBuffer(buffer->resource));

    // Create the submit info
    VkSubmitInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    info.commandBufferCount = 1;
    info.pCommandBuffers = &buffer->resource;

    // Submit to the queue
    KRAFT_VK_CHECK(vkQueueSubmit(queue, 1, &info, 0));

    // Wait for it to finish
    KRAFT_VK_CHECK(vkQueueWaitIdle(queue));
}

static i32 FindMemoryIndex(VulkanPhysicalDevice device, u32 type_filter, u32 property_flags) {
    for (u32 i = 0; i < device.memory_properties.memoryTypeCount; ++i) {
        VkMemoryType type = device.memory_properties.memoryTypes[i];
        if (type_filter & (1 << i) && (type.propertyFlags & property_flags) == property_flags) {
            return i;
        }
    }

    return -1;
}

static bool VulkanAllocateMemory(VkDeviceSize size, i32 type_filter, VkMemoryPropertyFlags property_flags, VkMemoryAllocateFlags allocate_flags, VkDeviceMemory* out) {
    i32 memory_type_index = FindMemoryIndex(g_vulkan_device.physical_device, type_filter, property_flags);
    if (memory_type_index == -1) {
        KERROR("[VulkanAllocateMemory]: Failed to find suitable memoryType");
        return false;
    }

    VkMemoryAllocateInfo info = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    info.allocationSize = size;
    info.memoryTypeIndex = memory_type_index;

    VkMemoryAllocateFlagsInfo flags_info = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
    if (allocate_flags) {
        flags_info.flags = allocate_flags;
        info.pNext = &flags_info;
    }

    VkResult result = vkAllocateMemory(g_vulkan_device.logical_device.handle, &info, g_vulkan_device.allocation_callbacks, out);
    KRAFT_VK_CHECK(result);

    return true;
}

static VkImageAspectFlags GetImageAspectMask(Format::Enum type) {
    if (type == Format::RGB8_UNORM || type == Format::RGBA8_UNORM || type == Format::BGRA8_UNORM || type == Format::BGR8_UNORM || type == Format::R32_SFLOAT) {
        return VK_IMAGE_ASPECT_COLOR_BIT;
    }

    if (type == Format::D16_UNORM || type == Format::D32_SFLOAT) {
        return VK_IMAGE_ASPECT_DEPTH_BIT;
    }

    if (type >= Format::D16_UNORM_S8_UINT) {
        return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    }

    return VK_IMAGE_ASPECT_COLOR_BIT;
}

static VulkanResourceManagerState* state = nullptr;

//
// Destroying resources; Vulkan ignores null handles, so empty pool slots are fine
//

static void CleanupRenderPass(VulkanRenderPass* render_pass) {
    VkDevice device = g_vulkan_device.logical_device.handle;
    vkDestroyFramebuffer(device, render_pass->framebuffer.handle, g_vulkan_device.allocation_callbacks);
    vkDestroyRenderPass(device, render_pass->handle, g_vulkan_device.allocation_callbacks);
    render_pass->framebuffer.handle = VK_NULL_HANDLE;
    render_pass->handle = VK_NULL_HANDLE;
}

static void CleanupTexture(VulkanTexture* texture) {
    VkDevice device = g_vulkan_device.logical_device.handle;
    vkDestroyImageView(device, texture->view, g_vulkan_device.allocation_callbacks);
    vkDestroyImage(device, texture->image, g_vulkan_device.allocation_callbacks);
    vkFreeMemory(device, texture->memory, g_vulkan_device.allocation_callbacks);
    *texture = {};
}

static void CleanupTextureSampler(VulkanTextureSampler* sampler) {
    vkDestroySampler(g_vulkan_device.logical_device.handle, sampler->sampler, g_vulkan_device.allocation_callbacks);
    *sampler = {};
}

static void CleanupBuffer(VulkanBuffer* buffer) {
    VkDevice device = g_vulkan_device.logical_device.handle;
    vkDestroyBuffer(device, buffer->handle, g_vulkan_device.allocation_callbacks);
    vkFreeMemory(device, buffer->memory, g_vulkan_device.allocation_callbacks);
    *buffer = {};
}

static void CleanupCommandBuffer(VulkanCommandBuffer* command_buffer) {
    if (command_buffer->resource) {
        vkFreeCommandBuffers(g_vulkan_device.logical_device.handle, command_buffer->pool, 1, &command_buffer->resource);
    }

    *command_buffer = {};
}

static void CleanupCommandPool(VulkanCommandPool* pool) {
    vkDestroyCommandPool(g_vulkan_device.logical_device.handle, pool->resource, g_vulkan_device.allocation_callbacks);
    *pool = {};
}

static void CleanupPipeline(VulkanPipeline* pipeline) {
    VkDevice device = g_vulkan_device.logical_device.handle;
    vkDestroyPipeline(device, pipeline->pipeline, g_vulkan_device.allocation_callbacks);
    vkDestroyPipelineLayout(device, pipeline->layout, g_vulkan_device.allocation_callbacks);
    for (u32 i = 0; i < pipeline->set_count; i++) {
        vkDestroyDescriptorSetLayout(device, pipeline->set_layouts[i], g_vulkan_device.allocation_callbacks);
    }

    *pipeline = {};
}

static void CleanupBindGroup(VulkanBindGroup* bind_group) {
    VkDevice device = g_vulkan_device.logical_device.handle;
    if (bind_group->owns_pool) {
        vkDestroyDescriptorPool(device, bind_group->pool, g_vulkan_device.allocation_callbacks);
    } else if (bind_group->set) {
        vkFreeDescriptorSets(device, bind_group->pool, 1, &bind_group->set);
    }

    vkDestroyDescriptorSetLayout(device, bind_group->layout, g_vulkan_device.allocation_callbacks);
    *bind_group = {};
}

static void Clear() {
    vkDeviceWaitIdle(g_vulkan_device.logical_device.handle);

    // Render passes can refer to textures, and command buffers come from the pools, so the order matters
    state->render_pass_pool.CleanupAll(CleanupRenderPass);
    state->texture_pool.CleanupAll(CleanupTexture);
    state->texture_sampler_pool.CleanupAll(CleanupTextureSampler);
    state->buffer_pool.CleanupAll(CleanupBuffer);
    state->cmd_buffer_pool.CleanupAll(CleanupCommandBuffer);
    state->cmd_pool_pool.CleanupAll(CleanupCommandPool);
    state->pipeline_pool.CleanupAll(CleanupPipeline);
    state->bind_group_pool.CleanupAll(CleanupBindGroup);
    for (u32 i = 0; i < state->descriptor_pool_count; i++) {
        vkDestroyDescriptorPool(g_vulkan_device.logical_device.handle, state->descriptor_pools[i], g_vulkan_device.allocation_callbacks);
        state->descriptor_pools[i] = VK_NULL_HANDLE;
    }

    state->descriptor_pool_count = 0;
}

static Handle<Texture> CreateTexture(const TextureDescription& description) {
    KASSERT(description.dimensions.x > 0 && description.dimensions.y > 0 && description.dimensions.z > 0 && description.dimensions.w > 0);

    VkDevice      device = g_vulkan_device.logical_device.handle;
    VulkanTexture output = {};

    // Create a VkImage
    if (description.tiling == TextureTiling::Linear) {
        KASSERT(description.type == TextureType::Type2D);
        // TODO: Depth format restrictions check
    }

    VkImageCreateInfo create_info = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    create_info.imageType = ToVulkanImageType(description.type);
    create_info.format = ToVulkanFormat(description.format);
    create_info.extent.width = (u32)description.dimensions.x;
    create_info.extent.height = (u32)description.dimensions.y;
    create_info.extent.depth = (u32)description.dimensions.z;
    create_info.mipLevels = description.mip_levels;
    create_info.arrayLayers = 1;
    create_info.samples = ToVulkanSampleCountFlagBits(description.sample_count);
    create_info.tiling = ToVulkanImageTiling(description.tiling);
    create_info.usage = ToVulkanImageUsageFlags(description.usage);
    create_info.sharingMode = ToVulkanSharingMode(description.sharing_mode);
    create_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    // If we have a depth format, ensure it is supported by the physical device
    if (description.format >= Format::D16_UNORM && create_info.format != g_vulkan_device.physical_device.depth_buffer_format) {
        VkImageFormatProperties format_properties;
        VkResult                result = vkGetPhysicalDeviceImageFormatProperties(
            g_vulkan_device.physical_device.handle, create_info.format, create_info.imageType, create_info.tiling, create_info.usage, create_info.flags, &format_properties
        );

        if (result == VK_ERROR_FORMAT_NOT_SUPPORTED) {
            KWARN(
                "Supplied image format: %s is not supported by the GPU; Falling back to default "
                "depth buffer format",
                Format::String(description.format)
            );
            create_info.format = g_vulkan_device.physical_device.depth_buffer_format;
        }
    }

    // Ensure the image format is supported
    VkResult result = vkCreateImage(device, &create_info, g_vulkan_device.allocation_callbacks, &output.image);
    if (result != VK_SUCCESS) {
        return Handle<Texture>::Invalid();
    }

    KRAFT_RENDERER_SET_OBJECT_NAME(output.image, VK_OBJECT_TYPE_IMAGE, description.debug_name);

    VkMemoryRequirements memory_requirements = {};
    vkGetImageMemoryRequirements(device, output.image, &memory_requirements);
    if (!VulkanAllocateMemory(memory_requirements.size, memory_requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0, &output.memory)) {
        return Handle<Texture>::Invalid();
    }

    KRAFT_RENDERER_SET_OBJECT_NAME(output.memory, VK_OBJECT_TYPE_DEVICE_MEMORY, description.debug_name);

    KRAFT_VK_CHECK(vkBindImageMemory(device, output.image, output.memory, 0));

    // Now create the image view
    VkImageViewCreateInfo view_create_info = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view_create_info.image = output.image;
    view_create_info.viewType = description.type == TextureType::Type2D ? VK_IMAGE_VIEW_TYPE_2D : (description.type == TextureType::Type1D ? VK_IMAGE_VIEW_TYPE_1D : VK_IMAGE_VIEW_TYPE_3D);
    view_create_info.format = create_info.format;
    view_create_info.subresourceRange.aspectMask = GetImageAspectMask(description.format);
    view_create_info.subresourceRange.baseArrayLayer = 0;
    view_create_info.subresourceRange.layerCount = 1;
    view_create_info.subresourceRange.baseMipLevel = 0;
    view_create_info.subresourceRange.levelCount = 1;
    view_create_info.components.r = ToVulkanComponentSwizzle(description.swizzle[0]);
    view_create_info.components.g = ToVulkanComponentSwizzle(description.swizzle[1]);
    view_create_info.components.b = ToVulkanComponentSwizzle(description.swizzle[2]);
    view_create_info.components.a = ToVulkanComponentSwizzle(description.swizzle[3]);

    KRAFT_VK_CHECK(vkCreateImageView(device, &view_create_info, g_vulkan_device.allocation_callbacks, &output.view));
    KRAFT_RENDERER_SET_OBJECT_NAME(output.view, VK_OBJECT_TYPE_IMAGE_VIEW, description.debug_name);

    return state->texture_pool.Insert(TextureMetadataFor(description), output);
}

static Handle<TextureSampler> CreateTextureSampler(const TextureSamplerDescription& description) {
    Handle<TextureSampler> existing = FindTextureSampler(&state->texture_sampler_pool, description);
    if (existing) {
        return existing;
    }

    VkDevice             device = g_vulkan_device.logical_device.handle;
    VulkanTextureSampler output = {};

    VkSamplerCreateInfo info = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.magFilter = ToVulkanFilter(description.mag_filter);
    info.minFilter = ToVulkanFilter(description.min_filter);
    info.addressModeU = ToVulkanSamplerAddressMode(description.wrap_mode_u);
    info.addressModeV = ToVulkanSamplerAddressMode(description.wrap_mode_v);
    info.addressModeW = ToVulkanSamplerAddressMode(description.wrap_mode_w);
    info.borderColor = VK_BORDER_COLOR_INT_OPAQUE_BLACK;
    info.compareEnable = description.compare > CompareOp::Never ? VK_TRUE : VK_FALSE;
    info.compareOp = ToVulkanCompareOp(description.compare);
    info.mipmapMode = ToVulkanSamplerMipMapMode(description.mip_map_mode);
    info.maxAnisotropy = description.anisotropy_enabled ? 16.0f : 1.0f;
    info.anisotropyEnable = description.anisotropy_enabled;
    info.unnormalizedCoordinates = VK_FALSE;

    KRAFT_VK_CHECK(vkCreateSampler(device, &info, g_vulkan_device.allocation_callbacks, &output.sampler));
    KRAFT_RENDERER_SET_OBJECT_NAME(output.sampler, VK_OBJECT_TYPE_SAMPLER, description.debug_name);

    TextureSampler metadata{.description = description};

    return state->texture_sampler_pool.Insert(metadata, output);
}

static Handle<Buffer> CreateBuffer(const BufferDescription& description) {
    VkDevice              device = g_vulkan_device.logical_device.handle;
    VulkanBuffer          output = {};
    VkMemoryPropertyFlags memory_properties = ToVulkanMemoryPropertyFlags(description.MemoryPropertyFlags);
    VkMemoryAllocateFlags allocate_flags = ToVulkanMemoryAllocateFlags(description.MemoryAllocationFlags);
    if (description.UsageFlags & BUFFER_USAGE_FLAGS_SHADER_DEVICE_ADDRESS) {
        allocate_flags |= VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    }

    u64 actual_size = description.Size; // TODO: Fix
    if (description.UsageFlags & BufferUsageFlags::BUFFER_USAGE_FLAGS_UNIFORM_BUFFER) {
        actual_size = math::AlignUp(actual_size, g_vulkan_device.physical_device.properties.limits.minUniformBufferOffsetAlignment);
    } else if (description.UsageFlags & BufferUsageFlags::BUFFER_USAGE_FLAGS_STORAGE_BUFFER) {
        actual_size = math::AlignUp(actual_size, g_vulkan_device.physical_device.properties.limits.minStorageBufferOffsetAlignment);
    }

    VkBufferCreateInfo create_info = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    create_info.size = actual_size;
    create_info.sharingMode = ToVulkanSharingMode(description.SharingMode);
    create_info.usage = ToVulkanBufferUsage(description.UsageFlags);

    KRAFT_VK_CHECK(vkCreateBuffer(device, &create_info, g_vulkan_device.allocation_callbacks, &output.handle));
    KRAFT_RENDERER_SET_OBJECT_NAME(output.handle, VK_OBJECT_TYPE_BUFFER, description.DebugName);

    VkMemoryRequirements memory_requirements;
    vkGetBufferMemoryRequirements(device, output.handle, &memory_requirements);

    if ((memory_properties & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) && FindMemoryIndex(g_vulkan_device.physical_device, memory_requirements.memoryTypeBits, memory_properties) == -1) {
        memory_properties &= ~VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    }

    if (!VulkanAllocateMemory(memory_requirements.size, memory_requirements.memoryTypeBits, memory_properties, allocate_flags, &output.memory)) {
        return Handle<Buffer>::Invalid();
    }

    if (description.BindMemory) {
        KRAFT_VK_CHECK(vkBindBufferMemory(device, output.handle, output.memory, 0));
    }

    // Get the device address if this buffer is to be used as a raw pointer in shaders
    if (description.UsageFlags & BUFFER_USAGE_FLAGS_SHADER_DEVICE_ADDRESS) {
        VkBufferDeviceAddressInfo addr_info = {VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
        addr_info.buffer = output.handle;
        output.device_address = vkGetBufferDeviceAddress(device, &addr_info);
    }

    void* ptr = nullptr;
    if (description.MapMemory) {
        vkMapMemory(device, output.memory, 0, VK_WHOLE_SIZE, 0, &ptr);
    }

    return state->buffer_pool.Insert({.size = actual_size, .ptr = ptr}, output);
}

static Handle<RenderPass> CreateRenderPass(const RenderPassDescription& description) {
#if KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    return Handle<RenderPass>::Invalid();
#endif

    VkDevice device = g_vulkan_device.logical_device.handle;

    VkSubpassDescription    subpasses[8];
    u32                     subpasses_index = 0;
    VkAttachmentReference   depth_attachment_ref;
    VkAttachmentReference   color_attachment_refs[31] = {};
    u32                     attachment_refs_index = 0;
    VkAttachmentDescription attachments[31 + 1] = {};
    VkImageView             framebuffer_image_views[31 + 1] = {};
    u32                     attachments_index = 0;

    bool has_depth_target = false;
    for (i32 i = 0; i < description.layout.subpasses.Size(); i++) {
        const RenderPassSubpass& subpass = description.layout.subpasses[i];
        subpasses[subpasses_index] = {};
        subpasses[subpasses_index].pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;

        if (subpass.depth_target) {
            has_depth_target = true;
            depth_attachment_ref.attachment = (u32)description.color_targets.Size(); // Depth attachment will always be at the end
            depth_attachment_ref.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

            subpasses[subpasses_index].pDepthStencilAttachment = &depth_attachment_ref;
        }

        if (subpass.color_target_slots.Size() > 0) {
            subpasses[subpasses_index].colorAttachmentCount = (u32)subpass.color_target_slots.Size();
            subpasses[subpasses_index].pColorAttachments = color_attachment_refs + attachment_refs_index;
            for (int j = 0; j < subpass.color_target_slots.Size(); j++) {
                color_attachment_refs[attachment_refs_index].attachment = subpass.color_target_slots[j];
                color_attachment_refs[attachment_refs_index].layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

                attachment_refs_index++;
            }
        }

        subpasses_index++;
    }

    // Create color attachments
    for (i32 i = 0; i < description.color_targets.Size(); i++) {
        const ColorTarget& target = description.color_targets[i];
        Texture*           texture = state->texture_pool.GetAuxiliaryData(target.texture);
        VulkanTexture*     vk_texture = state->texture_pool.Get(target.texture);

        attachments[attachments_index] = {};
        attachments[attachments_index].format = ToVulkanFormat(texture->format);
        attachments[attachments_index].loadOp = ToVulkanAttachmentLoadOp(target.load_op);
        attachments[attachments_index].storeOp = ToVulkanAttachmentStoreOp(target.store_op);
        attachments[attachments_index].samples = ToVulkanSampleCountFlagBits(texture->sample_count);
        attachments[attachments_index].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachments[attachments_index].finalLayout = ToVulkanImageLayout(target.next_usage);

        framebuffer_image_views[attachments_index] = vk_texture->view;

        attachments_index++;
    }

    if (has_depth_target) {
        Texture*       depth_texture = state->texture_pool.GetAuxiliaryData(description.depth_target.texture);
        VulkanTexture* vk_depth_texture = state->texture_pool.Get(description.depth_target.texture);

        attachments[attachments_index] = {};
        attachments[attachments_index].format = ToVulkanFormat(depth_texture->format);
        attachments[attachments_index].loadOp = ToVulkanAttachmentLoadOp(description.depth_target.load_op);
        attachments[attachments_index].storeOp = ToVulkanAttachmentStoreOp(description.depth_target.store_op);
        attachments[attachments_index].stencilLoadOp = ToVulkanAttachmentLoadOp(description.depth_target.stencil_load_op);
        attachments[attachments_index].stencilStoreOp = ToVulkanAttachmentStoreOp(description.depth_target.stencil_store_op);
        attachments[attachments_index].samples = ToVulkanSampleCountFlagBits(depth_texture->sample_count);
        attachments[attachments_index].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        // TODO: If we want to sample the depth-stencil texture, should this layout be
        // VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL ? Figure this out
        attachments[attachments_index].finalLayout = ToVulkanImageLayout(description.depth_target.next_usage);

        framebuffer_image_views[attachments_index] = vk_depth_texture->view;

        attachments_index++;
    }

    VkSubpassDependency dependencies[2];
    dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[0].dstSubpass = 0;
    dependencies[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dependencies[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dependencies[0].srcAccessMask = VK_ACCESS_NONE_KHR;
    dependencies[0].dstAccessMask =
        VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dependencies[0].dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;

    dependencies[1].srcSubpass = 0;
    dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dependencies[1].srcAccessMask =
        VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dependencies[1].dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
    dependencies[1].dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;

    VkRenderPassCreateInfo create_info = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    create_info.attachmentCount = attachments_index;
    create_info.pAttachments = attachments;
    create_info.dependencyCount = 2;
    create_info.pDependencies = dependencies;
    create_info.subpassCount = subpasses_index;
    create_info.pSubpasses = subpasses;

    VulkanRenderPass out_render_pass;
    KRAFT_VK_CHECK(vkCreateRenderPass(device, &create_info, g_vulkan_device.allocation_callbacks, &out_render_pass.handle));
    KRAFT_RENDERER_SET_OBJECT_NAME(out_render_pass.handle, VK_OBJECT_TYPE_RENDER_PASS, description.debug_name);

    out_render_pass.framebuffer.attachment_count = attachments_index;

    VkFramebufferCreateInfo info = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    info.attachmentCount = attachments_index;
    info.pAttachments = framebuffer_image_views;
    info.width = (u32)description.dimensions.x;
    info.height = (u32)description.dimensions.y;
    info.renderPass = out_render_pass.handle;
    info.layers = 1;

    KRAFT_VK_CHECK(vkCreateFramebuffer(device, &info, g_vulkan_device.allocation_callbacks, &out_render_pass.framebuffer.handle));
    KRAFT_RENDERER_SET_OBJECT_NAME(out_render_pass.framebuffer.handle, VK_OBJECT_TYPE_FRAMEBUFFER, description.debug_name);

    return state->render_pass_pool.Insert(
        {
            .dimensions = description.dimensions,
            .depth_target = description.depth_target,
            .color_targets = description.color_targets,
        },
        out_render_pass
    );
}

static Handle<CommandBuffer> CreateCommandBuffer(const CommandBufferDescription& description) {
    VkDevice device = g_vulkan_device.logical_device.handle;

    // If no command pool is specified, use the default one
    VulkanCommandPool* cmd_pool = {};
    if (description.CommandPool) {
        cmd_pool = state->cmd_pool_pool.Get(description.CommandPool);
    } else {
        cmd_pool = state->cmd_pool_pool.Get(g_vulkan_device.graphics_command_pool);
    }

    VkCommandBufferAllocateInfo allocate_info = {};
    allocate_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocate_info.commandPool = cmd_pool->resource;
    allocate_info.level = description.Primary ? VK_COMMAND_BUFFER_LEVEL_PRIMARY : VK_COMMAND_BUFFER_LEVEL_SECONDARY;
    allocate_info.commandBufferCount = 1;

    VulkanCommandBuffer out = {};
    KRAFT_VK_CHECK(vkAllocateCommandBuffers(device, &allocate_info, &out.resource));
    out.pool = cmd_pool->resource;

    KRAFT_RENDERER_SET_OBJECT_NAME(out.resource, VK_OBJECT_TYPE_COMMAND_BUFFER, description.DebugName);

    if (description.Begin) {
        VkCommandBufferBeginInfo begin_info = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin_info.flags |= description.SingleUse ? VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT : 0;
        begin_info.flags |= description.RenderPassContinue ? VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT : 0;
        begin_info.flags |= description.SimultaneousUse ? VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT : 0;
        KRAFT_VK_CHECK(vkBeginCommandBuffer(out.resource, &begin_info));
    }

    return state->cmd_buffer_pool.Insert({.Pool = description.CommandPool}, out);
}

static Handle<CommandPool> CreateCommandPool(const CommandPoolDescription& description) {
    VkDevice          device = g_vulkan_device.logical_device.handle;
    VulkanCommandPool out = {};

    VkCommandPoolCreateInfo info = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    info.queueFamilyIndex = description.QueueFamilyIndex;
    info.flags = ToVulkanCommandPoolCreateFlags(description.Flags);

    KRAFT_VK_CHECK(vkCreateCommandPool(device, &info, g_vulkan_device.allocation_callbacks, &out.resource));

    KRAFT_RENDERER_SET_OBJECT_NAME(out.resource, VK_OBJECT_TYPE_COMMAND_POOL, description.DebugName);

    return state->cmd_pool_pool.Insert({}, out);
}

// Creates the layout of a set of bindings
// Equal descriptions give compatible layouts, so a set made for one pipeline also works with another
// Returns VK_NULL_HANDLE on failure
static VkDescriptorSetLayout VulkanCreateDescriptorSetLayout(const PipelineSet& set) {
    KASSERT(set.binding_count <= KRAFT_RENDERER_MAX_BINDINGS_PER_SET);

    VkDescriptorSetLayoutBinding bindings[KRAFT_RENDERER_MAX_BINDINGS_PER_SET] = {};
    VkDescriptorBindingFlags     binding_flags[KRAFT_RENDERER_MAX_BINDINGS_PER_SET] = {};
    for (u32 i = 0; i < set.binding_count; i++) {
        bindings[i].binding = set.bindings[i].binding;
        bindings[i].descriptorType = ToVulkanResourceType(set.bindings[i].type);
        bindings[i].descriptorCount = set.bindings[i].count;
        bindings[i].stageFlags = ToVulkanShaderStageFlags(set.bindings[i].stages);
        if (set.bindless) {
            binding_flags[i] = VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT | VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT;
        }
    }

    VkDescriptorSetLayoutBindingFlagsCreateInfo flags_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO};
    flags_info.bindingCount = set.binding_count;
    flags_info.pBindingFlags = binding_flags;

    VkDescriptorSetLayoutCreateInfo create_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    create_info.bindingCount = set.binding_count;
    create_info.pBindings = bindings;
    if (set.push_descriptors) {
        create_info.flags |= VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
    }

    if (set.bindless) {
        create_info.flags |= VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
        create_info.pNext = &flags_info;
    }

    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    VkResult              result = vkCreateDescriptorSetLayout(g_vulkan_device.logical_device.handle, &create_info, g_vulkan_device.allocation_callbacks, &layout);
    if (result != VK_SUCCESS) {
        KERROR("[VulkanCreateDescriptorSetLayout]: vkCreateDescriptorSetLayout failed (%d)", result);
        return VK_NULL_HANDLE;
    }

    return layout;
}

// Fills in the Vulkan writes that put `entries` in a set
// `writes` and `infos` need room for entry_count each; the writes point into `infos`
// set: null when the writes are pushed into a command buffer
static void VulkanDescriptorWrites(VkDescriptorSet set, const BindGroupEntry* entries, u32 entry_count, VkWriteDescriptorSet* writes, VulkanDescriptorInfo* infos) {
    KASSERT(entry_count <= KRAFT_RENDERER_MAX_BIND_GROUP_ENTRIES);
    for (u32 i = 0; i < entry_count; i++) {
        const BindGroupEntry* entry = &entries[i];
        bool                  has_texture = entry->type == ResourceType::CombinedTextureSampler || entry->type == ResourceType::Texture;
        bool                  has_sampler = entry->type == ResourceType::CombinedTextureSampler || entry->type == ResourceType::Sampler;
        if (has_texture || has_sampler) {
            infos[i].image = {
                .sampler = has_sampler ? VulkanResourceManagerApi::GetTextureSampler(entry->sampler)->sampler : VK_NULL_HANDLE,
                .imageView = has_texture ? VulkanResourceManagerApi::GetTexture(entry->texture)->view : VK_NULL_HANDLE,
                .imageLayout = has_texture ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
            };
        } else {
            infos[i].buffer = {
                .buffer = VulkanResourceManagerApi::GetBuffer(entry->buffer)->handle,
                .offset = entry->buffer_offset,
                .range = entry->buffer_size > 0 ? entry->buffer_size : VK_WHOLE_SIZE,
            };
        }

        writes[i] = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = set,
            .dstBinding = entry->binding,
            .dstArrayElement = entry->array_index,
            .descriptorCount = 1,
            .descriptorType = ToVulkanResourceType(entry->type),
            // Vulkan only looks at the one descriptorType uses
            .pImageInfo = &infos[i].image,
            .pBufferInfo = &infos[i].buffer,
        };
    }
}

static void UpdateBindGroup(Handle<BindGroup> handle, const BindGroupEntry* entries, u32 entry_count) {
    VkWriteDescriptorSet writes[KRAFT_RENDERER_MAX_BIND_GROUP_ENTRIES];
    VulkanDescriptorInfo infos[KRAFT_RENDERER_MAX_BIND_GROUP_ENTRIES];
    VulkanDescriptorWrites(state->bind_group_pool.Get(handle)->set, entries, entry_count, writes, infos);
    vkUpdateDescriptorSets(g_vulkan_device.logical_device.handle, entry_count, writes, 0, nullptr);
}

static Handle<BindGroup> CreateBindGroup(const BindGroupDescription& description) {
    VkDevice        device = g_vulkan_device.logical_device.handle;
    VulkanBindGroup out = {.set_index = description.set_index};

    // Same layout the pipeline has, so they're compatible
    PipelineBinding bindings[KRAFT_RENDERER_MAX_BINDINGS_PER_SET] = {};
    PipelineSet     set = {.bindings = bindings, .binding_count = description.entry_count};
    if (description.bindless_set) {
        set = *description.bindless_set;
    } else {
        KASSERT(description.entry_count <= KRAFT_RENDERER_MAX_BINDINGS_PER_SET);
        for (u32 i = 0; i < description.entry_count; i++) {
            bindings[i] = {.binding = description.entries[i].binding, .type = description.entries[i].type, .count = 1, .stages = (u64)description.stage_flags};
        }
    }

    out.layout = VulkanCreateDescriptorSetLayout(set);
    if (!out.layout) {
        return Handle<BindGroup>::Invalid();
    }

    VkDescriptorSetAllocateInfo alloc_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc_info.descriptorSetCount = 1;
    alloc_info.pSetLayouts = &out.layout;

    // Try the last pool first
    VkResult result = VK_ERROR_OUT_OF_POOL_MEMORY;
    if (state->descriptor_pool_count > 0 && !set.bindless) {
        alloc_info.descriptorPool = state->descriptor_pools[state->descriptor_pool_count - 1];
        result = vkAllocateDescriptorSets(device, &alloc_info, &out.set);
    }

    // Create another pool if that one is full, or for a bindless set, which needs a different kind
    if (result == VK_ERROR_OUT_OF_POOL_MEMORY || result == VK_ERROR_FRAGMENTED_POOL) {
        if (!set.bindless && state->descriptor_pool_count == KRAFT_VULKAN_MAX_DESCRIPTOR_POOLS) {
            KERROR("[CreateBindGroup]: All %d descriptor pools are full", KRAFT_VULKAN_MAX_DESCRIPTOR_POOLS);
            vkDestroyDescriptorSetLayout(device, out.layout, g_vulkan_device.allocation_callbacks);
            return Handle<BindGroup>::Invalid();
        }

        VkDescriptorPoolSize pool_sizes[] = {
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 64},
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 64},
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 64},
            {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 64},
            {VK_DESCRIPTOR_TYPE_SAMPLER, 64},
        };

        VkDescriptorPoolCreateInfo pool_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pool_info.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
        pool_info.maxSets = 128;
        pool_info.poolSizeCount = KRAFT_C_ARRAY_SIZE(pool_sizes);
        pool_info.pPoolSizes = pool_sizes;

        if (set.bindless) {
            pool_sizes[0] = {ToVulkanResourceType(set.bindings[0].type), set.bindings[0].count};
            pool_info.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
            pool_info.maxSets = 1;
            pool_info.poolSizeCount = 1;
        }

        KRAFT_VK_CHECK(vkCreateDescriptorPool(device, &pool_info, g_vulkan_device.allocation_callbacks, &alloc_info.descriptorPool));
        if (!set.bindless) {
            state->descriptor_pools[state->descriptor_pool_count++] = alloc_info.descriptorPool;
        }

        result = vkAllocateDescriptorSets(device, &alloc_info, &out.set);
    }

    out.pool = alloc_info.descriptorPool;
    out.owns_pool = set.bindless;
    if (result != VK_SUCCESS) {
        KERROR("[CreateBindGroup]: vkAllocateDescriptorSets failed with %d", result);
        CleanupBindGroup(&out);
        return Handle<BindGroup>::Invalid();
    }

    Handle<BindGroup> handle = state->bind_group_pool.Insert({.set_index = description.set_index}, out);
    UpdateBindGroup(handle, description.entries, description.entry_count);
    return handle;
}

static void DestroyTexture(Handle<Texture> handle) {
    state->texture_pool.MarkForDelete(handle);
}

static void DestroyBuffer(Handle<Buffer> handle) {
    state->buffer_pool.MarkForDelete(handle);
}

static void DestroyRenderPass(Handle<RenderPass> handle) {
    state->render_pass_pool.MarkForDelete(handle);
}

// static void DestroyTextureSampler(Handle<TextureSampler> handle) {
//     state->texture_sampler_pool.MarkForDelete(handle);
// }

static void DestroyCommandBuffer(Handle<CommandBuffer> handle) {
    // TODO: Should single-use command buffers be destroyed immediately?
    state->cmd_buffer_pool.MarkForDelete(handle);
}

static void DestroyCommandPool(Handle<CommandPool> handle) {
    state->cmd_pool_pool.MarkForDelete(handle);
}

static Handle<Pipeline> CreatePipeline(const PipelineDescription& description) {
    VkDevice       device = g_vulkan_device.logical_device.handle;
    VulkanPipeline out = {};
    KASSERT(description.set_count <= KRAFT_RENDERER_MAX_SETS);

    out.set_count = description.set_count;
    out.push_constant_stages = ToVulkanShaderStageFlags(description.push_constant_stages);
    for (u32 i = 0; i < description.set_count; i++) {
        out.set_layouts[i] = VulkanCreateDescriptorSetLayout(description.sets[i]);
    }

    VkPushConstantRange        push_constants = {out.push_constant_stages, 0, description.push_constant_size};
    VkPipelineLayoutCreateInfo layout_info = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout_info.setLayoutCount = description.set_count;
    layout_info.pSetLayouts = out.set_layouts;
    layout_info.pushConstantRangeCount = description.push_constant_size > 0 ? 1 : 0;
    layout_info.pPushConstantRanges = &push_constants;
    VkResult result = vkCreatePipelineLayout(device, &layout_info, g_vulkan_device.allocation_callbacks, &out.layout);

    // Only needed while creating the pipeline
    VkPipelineShaderStageCreateInfo stages[4] = {};
    KASSERT(description.stage_count <= KRAFT_C_ARRAY_SIZE(stages));
    for (u32 i = 0; i < description.stage_count && result == VK_SUCCESS; i++) {
        stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[i].stage = ToVulkanShaderStageFlagBits(description.stages[i].stage);
        stages[i].pName = description.stages[i].entry_point;

        VkShaderModuleCreateInfo module_info = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        module_info.codeSize = description.stages[i].code_size;
        module_info.pCode = (const u32*)description.stages[i].code;
        result = vkCreateShaderModule(device, &module_info, g_vulkan_device.allocation_callbacks, &stages[i].module);
        // Vulkan leaves it undefined on failure, and it's destroyed below
        stages[i].module = result == VK_SUCCESS ? stages[i].module : VK_NULL_HANDLE;
    }

    VkVertexInputBindingDescription   vertex_binding = {0, description.vertex_stride, VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attributes[16] = {};
    KASSERT(description.vertex_attribute_count <= KRAFT_C_ARRAY_SIZE(attributes));
    for (u32 i = 0; i < description.vertex_attribute_count; i++) {
        attributes[i].location = description.vertex_attributes[i].location;
        attributes[i].binding = 0;
        attributes[i].format = ToVulkanFormat(ShaderDataType{description.vertex_attributes[i].format});
        attributes[i].offset = description.vertex_attributes[i].offset;
    }

    VkPipelineVertexInputStateCreateInfo vertex_input = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    if (description.vertex_stride > 0) {
        vertex_input.vertexBindingDescriptionCount = 1;
        vertex_input.pVertexBindingDescriptions = &vertex_binding;
        vertex_input.vertexAttributeDescriptionCount = description.vertex_attribute_count;
        vertex_input.pVertexAttributeDescriptions = attributes;
    }

    VkPipelineInputAssemblyStateCreateInfo input_assembly = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo viewport_state = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport_state.viewportCount = 1;
    viewport_state.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rasterization = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rasterization.polygonMode = ToVulkanPolygonMode(description.polygon_mode);
    rasterization.cullMode = ToVulkanCullModeFlagBits(description.cull_mode);
    rasterization.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterization.lineWidth = g_vulkan_device.physical_device.features.wideLines ? description.line_width : 1.0f;

    VkPipelineMultisampleStateCreateInfo multisample = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = (VkSampleCountFlagBits)(description.sample_count > 0 ? description.sample_count : 1);
    multisample.minSampleShading = 1.0f;

    VkPipelineDepthStencilStateCreateInfo depth_stencil = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth_stencil.depthTestEnable = description.depth_test > CompareOp::Never ? VK_TRUE : VK_FALSE;
    depth_stencil.depthWriteEnable = description.depth_write ? VK_TRUE : VK_FALSE;
    depth_stencil.depthCompareOp = ToVulkanCompareOp(description.depth_test);

    bool                                has_color = description.color_format != Format::Count;
    VkPipelineColorBlendAttachmentState blend = {};
    blend.blendEnable = description.blend ? VK_TRUE : VK_FALSE;
    if (description.blend) {
        blend.srcColorBlendFactor = ToVulkanBlendFactor(description.blend_state.src_color_blend_factor);
        blend.dstColorBlendFactor = ToVulkanBlendFactor(description.blend_state.dst_color_blend_factor);
        blend.colorBlendOp = ToVulkanBlendOp(description.blend_state.color_blend_op);
        blend.srcAlphaBlendFactor = ToVulkanBlendFactor(description.blend_state.src_alpha_blend_factor);
        blend.dstAlphaBlendFactor = ToVulkanBlendFactor(description.blend_state.dst_alpha_blend_factor);
        blend.alphaBlendOp = ToVulkanBlendOp(description.blend_state.alpha_blend_op);
    }
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

    VkPipelineColorBlendStateCreateInfo color_blend = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    color_blend.logicOp = VK_LOGIC_OP_COPY;
    color_blend.attachmentCount = has_color ? 1 : 0;
    color_blend.pAttachments = has_color ? &blend : nullptr;

    VkDynamicState                   dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic_state = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic_state.dynamicStateCount = KRAFT_C_ARRAY_SIZE(dynamic_states);
    dynamic_state.pDynamicStates = dynamic_states;

    VkFormat                      color_format = has_color ? ToVulkanFormat(description.color_format) : VK_FORMAT_UNDEFINED;
    VkPipelineRenderingCreateInfo rendering = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.colorAttachmentCount = has_color ? 1 : 0;
    rendering.pColorAttachmentFormats = has_color ? &color_format : nullptr;
    rendering.depthAttachmentFormat = description.depth_format != Format::Count ? ToVulkanFormat(description.depth_format) : VK_FORMAT_UNDEFINED;

    VkGraphicsPipelineCreateInfo pipeline_info = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pipeline_info.pNext = &rendering;
    pipeline_info.stageCount = description.stage_count;
    pipeline_info.pStages = stages;
    pipeline_info.pVertexInputState = &vertex_input;
    pipeline_info.pInputAssemblyState = &input_assembly;
    pipeline_info.pViewportState = &viewport_state;
    pipeline_info.pRasterizationState = &rasterization;
    pipeline_info.pMultisampleState = &multisample;
    pipeline_info.pDepthStencilState = &depth_stencil;
    pipeline_info.pColorBlendState = &color_blend;
    pipeline_info.pDynamicState = &dynamic_state;
    pipeline_info.layout = out.layout;
    pipeline_info.basePipelineIndex = -1;

    if (result == VK_SUCCESS) {
        result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipeline_info, g_vulkan_device.allocation_callbacks, &out.pipeline);
    }

    for (u32 i = 0; i < description.stage_count; i++) {
        vkDestroyShaderModule(device, stages[i].module, g_vulkan_device.allocation_callbacks);
    }

    if (result != VK_SUCCESS) {
        KERROR("[CreatePipeline]: Making %s failed (%d)", description.debug_name ? description.debug_name : "a pipeline", result);
        vkDestroyPipelineLayout(device, out.layout, g_vulkan_device.allocation_callbacks);
        for (u32 i = 0; i < out.set_count; i++) {
            vkDestroyDescriptorSetLayout(device, out.set_layouts[i], g_vulkan_device.allocation_callbacks);
        }

        return Handle<Pipeline>::Invalid();
    }

    if (description.debug_name) {
        KRAFT_RENDERER_SET_OBJECT_NAME(out.pipeline, VK_OBJECT_TYPE_PIPELINE, description.debug_name);
        KRAFT_RENDERER_SET_OBJECT_NAME(out.layout, VK_OBJECT_TYPE_PIPELINE_LAYOUT, description.debug_name);
    }

    return state->pipeline_pool.Insert({.set_count = out.set_count}, out);
}

static void DestroyPipeline(Handle<Pipeline> handle) {
    state->pipeline_pool.MarkForDelete(handle);
}

static void DestroyBindGroup(Handle<BindGroup> handle) {
    state->bind_group_pool.MarkForDelete(handle);
}

static u32 GetTextureSamplers(Handle<TextureSampler>* out_samplers, u32 max_count) {
    // Samplers are never destroyed, so there are no gaps
    u32 count = math::Min((u32)state->texture_sampler_pool.GetSize(), max_count);
    MemCpy(out_samplers, state->texture_sampler_pool.handles, count * sizeof(Handle<TextureSampler>));
    return count;
}

static u8* GetBufferData(Handle<Buffer> handle) {
    VkDevice      device = g_vulkan_device.logical_device.handle;
    Buffer*       buffer = state->buffer_pool.GetAuxiliaryData(handle);
    VulkanBuffer* gpu_buffer = state->buffer_pool.Get(handle);

    // Map the buffer first if it not mapped yet
    if (!buffer->ptr) {
        KRAFT_VK_CHECK(vkMapMemory(device, gpu_buffer->memory, 0, VK_WHOLE_SIZE, 0, &buffer->ptr));
    }

    return (u8*)buffer->ptr;
}

static u64 GetBufferDeviceAddress(Handle<Buffer> handle) {
    VulkanBuffer* buf = state->buffer_pool.Get(handle);
    return buf ? (u64)buf->device_address : 0;
}

static bool UploadTexture(Handle<Texture> texture, Handle<Buffer> buffer, u64 buffer_offset) {
    if (!TextureFits(&state->texture_pool, texture, BytesAfter(&state->buffer_pool, buffer, buffer_offset))) {
        return false;
    }

    Texture*       metadata = state->texture_pool.GetAuxiliaryData(texture);
    VulkanTexture* gpu_texture = state->texture_pool.Get(texture);
    VulkanBuffer*  gpu_buffer = state->buffer_pool.Get(buffer);

    // Allocate a single use command buffer
    Handle<CommandBuffer> temp_cmd_buffer = CreateCommandBuffer({
        .CommandPool = g_vulkan_device.graphics_command_pool,
        .Primary = true,
        .Begin = true,
        .SingleUse = true,
    });

    VulkanCommandBuffer* gpu_temp_cmd_buffer = state->cmd_buffer_pool.Get(temp_cmd_buffer);

    // Default image layout is undefined, so make it transfer dst optimal
    // This will change the image layout to VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL
    VulkanTransitionImageLayout(temp_cmd_buffer, texture, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

    // Copy the image pixels from the staging buffer to the image using the temp command buffer
    VkBufferImageCopy region = {};
    region.bufferOffset = buffer_offset;
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.baseArrayLayer = 0;
    region.imageSubresource.layerCount = 1;
    region.imageSubresource.mipLevel = 0;

    region.imageExtent.width = (u32)metadata->width;
    region.imageExtent.height = (u32)metadata->height;
    region.imageExtent.depth = 1;

    vkCmdCopyBufferToImage(gpu_temp_cmd_buffer->resource, gpu_buffer->handle, gpu_texture->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    // Transition the layout from VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL -> VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
    // so the image turns into a suitable format for the shader to read
    VulkanTransitionImageLayout(temp_cmd_buffer, texture, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    // End our temp command buffer
    VulkanEndAndSubmitSingleUseCommandBuffer(temp_cmd_buffer);
    DestroyCommandBuffer(temp_cmd_buffer);

    return true;
}

static bool WriteTexture(Handle<Texture> texture, const void* pixels, u64 size) {
    if (!TextureFits(&state->texture_pool, texture, pixels ? size : UINT64_MAX)) {
        return false;
    }

    // UploadTexture waits for the copy, so frame memory is fine here
    Texture*   metadata = state->texture_pool.GetAuxiliaryData(texture);
    u64        texture_size = (u64)metadata->width * (u64)metadata->height * Format::PixelSize(metadata->format);
    BufferView staging = ResourceManager->CreateTempBuffer(texture_size);
    if (!staging.Ptr) {
        return false;
    }

    if (pixels) {
        MemCpy(staging.Ptr, pixels, texture_size);
    } else {
        MemZero(staging.Ptr, texture_size);
    }

    if (!UploadTexture(texture, staging.GPUBuffer, staging.Offset)) {
        KERROR("[WriteTexture]: Uploading %s failed", metadata->debug_name);
        return false;
    }

    return true;
}

static bool UploadBuffer(const UploadBufferDescription& description) {
    if (!UploadFits(&state->buffer_pool, description)) {
        return false;
    }

    VulkanBuffer* src = state->buffer_pool.Get(description.src_buffer);
    VulkanBuffer* dst = state->buffer_pool.Get(description.dst_buffer);

    // Allocate a single use command buffer
    Handle<CommandBuffer> temp_cmd_buf = CreateCommandBuffer({
        .CommandPool = g_vulkan_device.graphics_command_pool,
        .Primary = true,
        .Begin = true,
        .SingleUse = true,
    });

    VulkanCommandBuffer* gpu_temp_cmd_buf = state->cmd_buffer_pool.Get(temp_cmd_buf);

    VkBufferCopy buffer_copy_info = {};
    buffer_copy_info.size = description.size;
    buffer_copy_info.srcOffset = description.src_offset;
    buffer_copy_info.dstOffset = description.dst_offset;

    vkCmdCopyBuffer(gpu_temp_cmd_buf->resource, src->handle, dst->handle, 1, &buffer_copy_info);
    VulkanEndAndSubmitSingleUseCommandBuffer(temp_cmd_buf);
    DestroyCommandBuffer(temp_cmd_buf);

    return true;
}

static bool ReadTextureData(const ReadTextureDataDescription& description) {
    KASSERT(description.OutBuffer);

    u32 width_to_read, height_to_read, row_size;
    if (!TextureAreaToRead(&state->texture_pool, description, &width_to_read, &height_to_read, &row_size)) {
        return false;
    }

    u32        staging_buffer_size = row_size * height_to_read;
    BufferView staging_buffer = ResourceManager->AllocateFrameMemory(staging_buffer_size, 16, BUFFER_USAGE_FLAGS_TRANSFER_DST);
    if (!staging_buffer.Ptr) {
        return false;
    }

    Texture*       metadata = state->texture_pool.GetAuxiliaryData(description.SrcTexture);
    VulkanTexture* gpu_texture = state->texture_pool.Get(description.SrcTexture);
    VulkanBuffer*  gpu_buffer = state->buffer_pool.Get(staging_buffer.GPUBuffer);

    Handle<CommandBuffer> temp_cmd_buf = description.CmdBuffer;
    VulkanCommandBuffer*  gpu_temp_cmd_buf;
    if (description.CmdBuffer) {
        gpu_temp_cmd_buf = state->cmd_buffer_pool.Get(description.CmdBuffer);
    } else {
        // Allocate a single use command buffer
        temp_cmd_buf = CreateCommandBuffer({
            .CommandPool = g_vulkan_device.graphics_command_pool,
            .Primary = true,
            .Begin = true,
            .SingleUse = true,
        });

        gpu_temp_cmd_buf = state->cmd_buffer_pool.Get(temp_cmd_buf);
    }

    // VK_IMAGE_LAYOUT_UNDEFINED would let the driver throw the pixels away
    VulkanTransitionImageLayout(temp_cmd_buf, description.SrcTexture, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);

    VkBufferImageCopy region = {
        .bufferOffset = staging_buffer.Offset,
        .bufferRowLength = 0,
        .bufferImageHeight = 0,
        .imageSubresource =
            {
                .aspectMask = GetImageAspectMask(metadata->format),
                .mipLevel = 0,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
        .imageOffset =
            {
                .x = description.OffsetX,
                .y = description.OffsetY,
            },
        .imageExtent =
            {
                .width = width_to_read,
                .height = height_to_read,
                .depth = 1,
            },
    };

    vkCmdCopyImageToBuffer(gpu_temp_cmd_buf->resource, gpu_texture->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, gpu_buffer->handle, 1, &region);

    // Transition the image back to a "shader friendly" layout
    VulkanTransitionImageLayout(temp_cmd_buf, description.SrcTexture, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    VulkanEndAndSubmitSingleUseCommandBuffer(temp_cmd_buf);
    DestroyCommandBuffer(temp_cmd_buf);

    MemCpy(description.OutBuffer, staging_buffer.Ptr, staging_buffer_size);

    return true;
}

static Texture* GetTextureMetadata(Handle<Texture> handle) {
    return state->texture_pool.GetAuxiliaryData(handle);
}

static RenderPass* GetRenderPassMetadata(Handle<RenderPass> handle) {
    return state->render_pass_pool.GetAuxiliaryData(handle);
}

static void StartFrame(u64 frame_slot) {
    FrameMemoryStartFrame(&state->frame_memory, frame_slot);
}

static BufferView AllocateFrameMemory(u64 size, u64 alignment, u64 usage) {
    return FrameMemoryAllocate(&state->frame_memory, size, alignment, usage);
}

static void EndFrame(u64 frame_number) {
    // Render passes go first because they may refer to textures
    state->render_pass_pool.Cleanup(CleanupRenderPass);
    state->texture_pool.Cleanup(CleanupTexture);
    state->texture_sampler_pool.Cleanup(CleanupTextureSampler);
    state->buffer_pool.Cleanup(CleanupBuffer);
    state->cmd_buffer_pool.Cleanup(CleanupCommandBuffer);
    state->cmd_pool_pool.Cleanup(CleanupCommandPool);
    state->pipeline_pool.Cleanup(CleanupPipeline);
    state->bind_group_pool.Cleanup(CleanupBindGroup);
}

VulkanTexture* VulkanResourceManagerApi::GetTexture(Handle<Texture> handle) {
    return state->texture_pool.Get(handle);
}

VulkanTextureSampler* VulkanResourceManagerApi::GetTextureSampler(Handle<TextureSampler> handle) {
    return state->texture_sampler_pool.Get(handle);
}

VulkanBuffer* VulkanResourceManagerApi::GetBuffer(Handle<Buffer> handle) {
    return state->buffer_pool.Get(handle);
}

VulkanRenderPass* VulkanResourceManagerApi::GetRenderPass(Handle<RenderPass> handle) {
    return state->render_pass_pool.Get(handle);
}

VulkanCommandBuffer* VulkanResourceManagerApi::GetCommandBuffer(Handle<CommandBuffer> handle) {
    return state->cmd_buffer_pool.Get(handle);
}

VulkanCommandPool* VulkanResourceManagerApi::GetCommandPool(Handle<CommandPool> handle) {
    return state->cmd_pool_pool.Get(handle);
}

VulkanBindGroup* VulkanResourceManagerApi::GetBindGroup(Handle<BindGroup> handle) {
    return state->bind_group_pool.Get(handle);
}

VulkanPipeline* VulkanResourceManagerApi::GetPipeline(Handle<Pipeline> handle) {
    return state->pipeline_pool.Get(handle);
}

VkDeviceAddress VulkanResourceManagerApi::GetBufferDeviceAddress(Handle<Buffer> handle) {
    VulkanBuffer* buf = GetBuffer(handle);
    return buf ? buf->device_address : 0;
}

struct ResourceManager* CreateVulkanResourceManager(ArenaAllocator* arena, u32 texture_capacity) {
    state = ArenaPush(arena, VulkanResourceManagerState);
    state->texture_pool.Grow((u16)texture_capacity);
    state->texture_sampler_pool.Grow(4);
    state->buffer_pool.Grow(1024);
    state->render_pass_pool.Grow(16);
    state->cmd_buffer_pool.Grow(16);
    state->cmd_pool_pool.Grow(1);
    state->bind_group_pool.Grow(128);
    state->pipeline_pool.Grow(64);

    struct ResourceManager* api = ArenaPush(arena, struct ResourceManager);
    api->Clear = Clear;
    api->CreateTexture = CreateTexture;
    api->CreateTextureSampler = CreateTextureSampler;
    api->CreateBuffer = CreateBuffer;
    api->CreateRenderPass = CreateRenderPass;
    api->CreateCommandBuffer = CreateCommandBuffer;
    api->CreateCommandPool = CreateCommandPool;
    api->CreateBindGroup = CreateBindGroup;
    api->CreatePipeline = CreatePipeline;
    api->DestroyTexture = DestroyTexture;
    // api->DestroyTextureSampler = DestroyTextureSampler;
    api->DestroyBuffer = DestroyBuffer;
    api->DestroyRenderPass = DestroyRenderPass;
    api->DestroyCommandBuffer = DestroyCommandBuffer;
    api->DestroyCommandPool = DestroyCommandPool;
    api->DestroyBindGroup = DestroyBindGroup;
    api->UpdateBindGroup = UpdateBindGroup;
    api->GetTextureSamplers = GetTextureSamplers;
    api->DestroyPipeline = DestroyPipeline;
    api->GetBufferData = GetBufferData;
    api->GetBufferDeviceAddress = GetBufferDeviceAddress;
    api->AllocateFrameMemory = AllocateFrameMemory;
    api->UploadTexture = UploadTexture;
    api->WriteTexture = WriteTexture;
    api->UploadBuffer = UploadBuffer;
    api->ReadTextureData = ReadTextureData;
    api->GetTextureMetadata = GetTextureMetadata;
    api->GetRenderPassMetadata = GetRenderPassMetadata;
    api->StartFrame = StartFrame;
    api->EndFrame = EndFrame;

    return api;
}

void DestroyVulkanResourceManager(struct ResourceManager* resource_manager) {
    state->pipeline_pool.Destroy();
    state->bind_group_pool.Destroy();
    state->cmd_pool_pool.Destroy();
    state->cmd_buffer_pool.Destroy();
    state->render_pass_pool.Destroy();
    state->buffer_pool.Destroy();
    state->texture_pool.Destroy();
    state->texture_sampler_pool.Destroy();
}
} // namespace kraft::r
