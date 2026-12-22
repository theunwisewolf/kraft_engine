#include <vulkan/vulkan_core.h>

#include <volk/volk.h>
#include <vulkan/vulkan.h>

#include <GLFW/glfw3.h>

#include <kraft_includes.h>
#include <kraft_types.h>

#if defined(KRAFT_PLATFORM_WINDOWS)
#include <dxgi.h>
#pragma comment(lib, "dxgi")
#endif

#define KRAFT_VK_CHECK(expression)                                                                                                                                                                     \
    do {                                                                                                                                                                                               \
        KRAFT_ASSERT(expression == VK_SUCCESS)                                                                                                                                                         \
    } while (0)

#define KRAFT_VULKAN_MAX_BINDINGS 32
#define KRAFT_VULKAN_NUM_INBUILT_DESCRIPTOR_SETS 3
#define KRAFT_VULKAN_NUM_CUSTOM_DESCRIPTOR_SETS 4
#define KRAFT_VULKAN_MAX_DESCRIPTOR_SETS_PER_SHADER KRAFT_VULKAN_NUM_INBUILT_DESCRIPTOR_SETS + KRAFT_VULKAN_NUM_CUSTOM_DESCRIPTOR_SETS
#define KRAFT_VULKAN_MAX_BINDINGS_PER_SET 16

// We use the first 4-bits of the texture id to figure out the sampler index
// So the max samplers allowed are 2^4
#define KRAFT_VULKAN_MAX_SAMPLERS_ALLOWED 16

#ifdef KRAFT_RENDERER_DEBUG
// Names a Vulkan object for graphics debuggers; does nothing when the instance has no debug utils
#define KRAFT_RENDERER_SET_OBJECT_NAME(object, type, name)                                                                                                                                             \
    do {                                                                                                                                                                                               \
        kraft::r::VulkanContext* ctx = kraft::r::VulkanRendererBackend::Context();                                                                                                                     \
        if (ctx->SetObjectName) {                                                                                                                                                                      \
            ctx->SetObjectName((u64)(object), type, name);                                                                                                                                             \
        }                                                                                                                                                                                              \
    } while (0)
#else
#define KRAFT_RENDERER_SET_OBJECT_NAME(object, type, name)
#endif

namespace kraft::r {

struct VulkanDescriptorState
{
    u8 generations[KRAFT_VULKAN_MAX_SWAPCHAIN_IMAGES];
};

struct VulkanMaterialData
{
    u64                   instance_ubo_offset;
    VkDescriptorSet       local_descriptor_sets[KRAFT_VULKAN_MAX_SWAPCHAIN_IMAGES];
    VulkanDescriptorState descriptor_states[KRAFT_VULKAN_MAX_BINDINGS];
};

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

//
// End resources
//

struct VulkanPipeline
{
    VkPipelineLayout layout;
    VkPipeline       handle;
};

struct VulkanPipelineDescription
{
    VkVertexInputAttributeDescription* attributes;
    u32                                attribute_count;
    VkDescriptorSetLayout*             descriptor_set_layouts;
    u32                                descriptor_set_layout_count;
    VkPipelineShaderStageCreateInfo*   shader_stages;
    u32                                shader_stage_count;
    VkViewport                         viewport;
    VkRect2D                           scissor;
    bool                               is_wireframe;
};

struct VulkanFence
{
    VkFence handle;
    bool    signalled;
};

enum VulkanCommandBufferState
{
    VULKAN_COMMAND_BUFFER_STATE_NOT_ALLOCATED,
    VULKAN_COMMAND_BUFFER_STATE_READY,
    VULKAN_COMMAND_BUFFER_STATE_RECORDING,
    VULKAN_COMMAND_BUFFER_STATE_IN_RENDER_PASS,
    VULKAN_COMMAND_BUFFER_STATE_RECORDING_ENDED,
    VULKAN_COMMAND_BUFFER_STATE_SUBMITTED,
};

struct VulkanCommandBuffer
{
    VkCommandBuffer          resource;
    VkCommandPool            pool;
    VulkanCommandBufferState state;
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

struct VulkanQueueFamilyInfo
{
    i32 graphics_queue_index;
    i32 compute_queue_index;
    i32 transfer_queue_index;
    i32 present_queue_index;
};

struct VulkanSwapchainSupportInfo
{
    u32                      format_count;
    u32                      present_mode_count;
    VkSurfaceCapabilitiesKHR surface_capabilities;
    VkSurfaceFormatKHR*      formats;
    VkPresentModeKHR*        present_modes;
};

struct VulkanPhysicalDevice
{
    VkPhysicalDevice                 handle;
    VkPhysicalDeviceProperties       properties;
    VkPhysicalDeviceFeatures         features;
    VkPhysicalDeviceMemoryProperties memory_properties;
    VulkanQueueFamilyInfo            queue_family_info;
    VulkanSwapchainSupportInfo       swapchain_support_info;
    VkFormat                         depth_buffer_format;
    bool                             supports_device_local_host_visible;
};

struct VulkanLogicalDevice
{
    VulkanPhysicalDevice physical_device;
    VkDevice             handle;
    VkQueue              graphics_queue;
    VkQueue              compute_queue;
    VkQueue              transfer_queue;
    VkQueue              present_queue;
};

struct VulkanSwapchain
{
    VkSwapchainKHR     resource;
    VkSurfaceFormatKHR image_format;
    VkImage            images[KRAFT_VULKAN_MAX_SWAPCHAIN_IMAGES];
    VkImageView        image_views[KRAFT_VULKAN_MAX_SWAPCHAIN_IMAGES];
    // The images can be copied from, so frames can be read back; see RendererOptions::allow_frame_capture
    bool               capturable;
    u8                 current_frame;
    u8                 max_frames_in_flight;
    u32                image_count;
    VulkanFramebuffer* framebuffers;

    // Depending on msaa_sample_count, this will either be MSAA or 1-Sample
    Handle<Texture> depth_attachment;

    // MSAA render targets
    Handle<Texture>       msaa_color_attachment;
    VkSampleCountFlagBits msaa_sample_count = VK_SAMPLE_COUNT_1_BIT;
};

struct VulkanContext
{
    RendererOptions*       options;
    VkInstance             instance;
    VkAllocationCallbacks* allocation_callbacks;
    VulkanPhysicalDevice   physical_device;
    VulkanLogicalDevice    logical_device;
    VkSurfaceKHR           surface;
    u32                    framebuffer_width;
    u32                    framebuffer_height;
    VulkanSwapchain        swapchain;
#if KRAFT_ENABLE_VK_DYNAMIC_RENDERING
#else
    VulkanRenderPass main_render_pass;
#endif
    Handle<CommandPool>   graphics_command_pool;
    Handle<CommandBuffer> graphics_command_buffers[3];
    Handle<CommandBuffer> active_command_buffer;
    VulkanFence*          wait_fences;
    // VkCommandPool          graphics_command_pool;
    // If everything was perfect, this mapping below would not be needed
    // but, what I saw happening was on an M1 Mac, vkAcquireNextImageKHR
    // was returning an image for which the associated command buffers
    // were still active. So it was just spitting errors. The fix was to
    // associate a fence with each image and before rendering begins,
    // just wait on the acquired image's corresponding fence. This works
    // both on Mac and Windows. Maybe I am doing something wrong.
    VulkanFence**         in_flight_image_to_fence_map;
    VkSemaphore*          image_available_semaphores;
    VkSemaphore*          render_complete_semaphores;
    u32                   current_swapchain_image_index;

#ifdef KRAFT_RENDERER_DEBUG
    VkDebugUtilsMessengerEXT debug_messenger;
    void (*SetObjectName)(u64 object, VkObjectType object_type, const char* name);
#endif

    ArenaAllocator* arena;

    // Global Data
    VkDescriptorPool       global_descriptor_pool;
    VkDescriptorSetLayout  descriptor_set_layouts[16];
    VkDescriptorSet        global_textures_descriptor_set;
    u8                     descriptor_set_layouts_count = 0;
    Handle<TextureSampler> default_texture_sampler;
};

struct VulkanPhysicalDeviceRequirements
{
    bool         graphics;
    bool         present;
    bool         transfer;
    bool         compute;
    bool         discrete_gpu;
    bool         depth_buffer;
    u16          device_extensions_count;
    const char** device_extensions;

    GpuPreference gpu_preference;
    // The LUID of the GPU the window's monitor is connected to, for GPU_PREFERENCE_DISPLAY
    // has_display_luid is false where that isn't known
    bool          has_display_luid;
    u8            display_luid[VK_LUID_SIZE];
};

struct VulkanShader
{
    VkPipelineLayout      pipeline_layout;
    VkDescriptorSetLayout descriptor_set_layouts[KRAFT_VULKAN_NUM_CUSTOM_DESCRIPTOR_SETS];
    VkDescriptorSet       descriptor_sets[KRAFT_VULKAN_NUM_CUSTOM_DESCRIPTOR_SETS];

    u32         pipeline_count;
    VkPipeline* pipelines; // One per variant
};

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

struct VulkanBindGroup
{
    VkDescriptorSet       set;
    VkDescriptorSetLayout layout;
};

//
// Resource manager state
//

struct TempMemoryBlock
{
    BufferView       block;
    TempMemoryBlock* next;
    TempMemoryBlock* prev;
};

struct VulkanTempMemoryBlockAllocator
{
    u64              current_free_offset = u64(-1); // Offset of the memory that is current free
    u64              block_size = 0; // Size of each "block" to allocate
    u64              allocation_count = 0; // Number of allocations
    TempMemoryBlock* current_block = nullptr; // Current Memory block

    void Initialize(ArenaAllocator* arena, u64 block_size);
    void Destroy();
    void Clear();

    BufferView Allocate(ArenaAllocator* arena, u64 size, u64 alignment);
    BufferView AllocateGPUMemory(ArenaAllocator* arena);
};

struct VulkanResourceManagerState
{
    ArenaAllocator*                            arena;
    Pool<VulkanTexture, Texture>               texture_pool;
    Pool<VulkanTextureSampler, TextureSampler> texture_sampler_pool;
    Pool<VulkanBuffer, Buffer>                 buffer_pool;
    Pool<VulkanRenderPass, RenderPass>         render_pass_pool;
    Pool<VulkanCommandBuffer, CommandBuffer>   cmd_buffer_pool;
    Pool<VulkanCommandPool, CommandPool>       cmd_pool_pool;
    Pool<VulkanBindGroup, BindGroup>           bind_group_pool;
    VkDescriptorPool                           descriptor_pool = VK_NULL_HANDLE;
    VulkanTempMemoryBlockAllocator*            temp_gpu_allocator = nullptr;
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
    static BindGroup*            GetBindGroupMetadata(Handle<BindGroup> handle);

    // Returns the number of active samplers and fills out_samplers with their VkSampler handles
    static u32 GetActiveSamplers(VkSampler* out_samplers, u32 max_count);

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
    static VkDescriptorType mapping[ResourceType::Count] = {
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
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

static inline VkCullModeFlags ToVulkanCullModeFlags(u64 flags) {
    VkCullModeFlags result = 0;

    result |= (flags & CullModeFlags::None) ? VK_CULL_MODE_NONE : 0;
    result |= (flags & CullModeFlags::Front) ? VK_CULL_MODE_FRONT_BIT : 0;
    result |= (flags & CullModeFlags::Back) ? VK_CULL_MODE_BACK_BIT : 0;
    result |= (flags & CullModeFlags::FrontAndBack) ? VK_CULL_MODE_FRONT_AND_BACK : 0;

    return result;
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

static inline VkSampleCountFlags ToVulkanSampleCountFlags(u64 flags) {
    VkSampleCountFlags result = 0;

    result |= (flags & TEXTURE_SAMPLE_COUNT_FLAGS_1) ? VK_SAMPLE_COUNT_1_BIT : 0;
    result |= (flags & TEXTURE_SAMPLE_COUNT_FLAGS_2) ? VK_SAMPLE_COUNT_2_BIT : 0;
    result |= (flags & TEXTURE_SAMPLE_COUNT_FLAGS_4) ? VK_SAMPLE_COUNT_4_BIT : 0;
    result |= (flags & TEXTURE_SAMPLE_COUNT_FLAGS_8) ? VK_SAMPLE_COUNT_8_BIT : 0;
    result |= (flags & TEXTURE_SAMPLE_COUNT_FLAGS_16) ? VK_SAMPLE_COUNT_16_BIT : 0;
    result |= (flags & TEXTURE_SAMPLE_COUNT_FLAGS_32) ? VK_SAMPLE_COUNT_32_BIT : 0;
    result |= (flags & TEXTURE_SAMPLE_COUNT_FLAGS_64) ? VK_SAMPLE_COUNT_64_BIT : 0;

    return result;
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
    result |= (flags & BUFFER_USAGE_FLAGS_INDEX_BUFFER) ? VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT : 0;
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

static inline VkCommandPoolCreateFlagBits ToVulkanCommandPoolCreateFlagBits(CommandPoolCreateFlags flag) {
    // We have a 1-1 mapping to the vulkan type
    return (VkCommandPoolCreateFlagBits)flag;
}

static inline VkCommandPoolCreateFlags ToVulkanCommandPoolCreateFlags(i32 flags) {
    VkCommandPoolCreateFlags result = 0;
    result |= (flags & COMMAND_POOL_CREATE_FLAGS_TRANSIENT_BIT) ? VK_COMMAND_POOL_CREATE_TRANSIENT_BIT : 0;
    result |= (flags & COMMAND_POOL_CREATE_FLAGS_RESET_COMMAND_BUFFER_BIT) ? VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT : 0;
    result |= (flags & COMMAND_POOL_CREATE_FLAGS_PROTECTED_BIT) ? VK_COMMAND_POOL_CREATE_PROTECTED_BIT : 0;

    return result;
}

//
// Devices
//

bool CheckDepthFormatSupport(VkPhysicalDevice device, VkPhysicalDeviceProperties properties, VulkanPhysicalDeviceRequirements* requirements, VkFormat* out) {
    // No depth buffer required
    if (!requirements->depth_buffer) {
        return true;
    }

    const int candidate_count = 5;
    VkFormat  candidates[candidate_count] = {
        VK_FORMAT_D32_SFLOAT,
        VK_FORMAT_D32_SFLOAT_S8_UINT,
        VK_FORMAT_D24_UNORM_S8_UINT,
        VK_FORMAT_D16_UNORM_S8_UINT,
        VK_FORMAT_D16_UNORM,
    };

    for (int i = 0; i < candidate_count; ++i) {
        VkFormatProperties properties;
        vkGetPhysicalDeviceFormatProperties(device, candidates[i], &properties);
        if (properties.linearTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT || properties.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
            *out = candidates[i];
            return true;
        }
    }

    *out = VK_FORMAT_UNDEFINED;
    KDEBUG("Skipping device %s because device does not support the required depth buffer format", properties.deviceName);
    return false;
}

bool CheckSwapchainSupport(VkPhysicalDeviceProperties properties, VulkanSwapchainSupportInfo info) {
    if (info.format_count <= 0) {
        KDEBUG("Skipping device %s because swapchain has no formats", properties.deviceName);
        return false;
    }

    if (info.present_mode_count <= 0) {
        KDEBUG("Skipping device %s because swapchain has no present modes", properties.deviceName);
        return false;
    }

    return true;
}

bool CheckQueueSupport(
    ArenaAllocator*                   arena,
    VkPhysicalDevice                  physical_device,
    VkPhysicalDeviceProperties        properties,
    VkSurfaceKHR                      surface,
    VulkanPhysicalDeviceRequirements* requirements,
    VulkanQueueFamilyInfo*            queue_family_info
) {
    u32 queue_family_count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physical_device, &queue_family_count, nullptr);

    VkQueueFamilyProperties* queue_families = ArenaPushArray(arena, VkQueueFamilyProperties, queue_family_count);
    vkGetPhysicalDeviceQueueFamilyProperties(physical_device, &queue_family_count, queue_families);

    // We want find dedicated queues for transfer and compute
    int min_transfer_score = 0xffff;
    int min_compute_score = 0xffff;
    for (u32 j = 0; j < queue_family_count; ++j) {
        VkQueueFamilyProperties queue_family = queue_families[j];
        int                     transfer_score = 0;
        int                     compute_score = 0;

        if (queue_family.queueFlags & VK_QUEUE_GRAPHICS_BIT) {
            transfer_score++;
            compute_score++;
            queue_family_info->graphics_queue_index = j;
        }

        if (queue_family.queueFlags & VK_QUEUE_COMPUTE_BIT) {
            transfer_score++;

            // This queue also supports transfer
            if (queue_family.queueFlags & VK_QUEUE_TRANSFER_BIT) {
                compute_score++;
            }

            if (compute_score < min_compute_score) {
                queue_family_info->compute_queue_index = j;
                min_compute_score = compute_score;
            }
        }

        if (queue_family.queueFlags & VK_QUEUE_TRANSFER_BIT) {
            if (transfer_score < min_transfer_score) {
                queue_family_info->transfer_queue_index = j;
                min_transfer_score = transfer_score;
            }
        }

        // Check presentation support
        {
            VkBool32 supported = VK_FALSE;
            KRAFT_VK_CHECK(vkGetPhysicalDeviceSurfaceSupportKHR(physical_device, j, surface, &supported));
            if (supported) {
                queue_family_info->present_queue_index = j;
            }
        }
    }

    ArenaPop(arena, sizeof(VkQueueFamilyProperties) * queue_family_count);

    u32 unsupported_queue_count = 0;
    if (requirements->graphics && queue_family_info->graphics_queue_index == -1) {
        KDEBUG("Device '%s' does not support a 'graphics' queue.", properties.deviceName);
        unsupported_queue_count++;
    }

    if (requirements->compute && queue_family_info->compute_queue_index == -1) {
        KDEBUG("Device '%s' does not support a 'compute' queue.", properties.deviceName);
        unsupported_queue_count++;
    }

    if (requirements->transfer && queue_family_info->transfer_queue_index == -1) {
        KDEBUG("Device '%s' does not support a 'transfer' queue.", properties.deviceName);
        unsupported_queue_count++;
    }

    if (requirements->present && queue_family_info->present_queue_index == -1) {
        KDEBUG("Device '%s' does not support a 'present' queue.", properties.deviceName);
        unsupported_queue_count++;
    }

    if (unsupported_queue_count > 0) {
        KDEBUG("Skipping device %s because one or more required queue families are unsupported.", properties.deviceName);
        return false;
    }

    return true;
}

bool CheckExtensionsSupport(ArenaAllocator* arena, VkPhysicalDevice device, VkPhysicalDeviceProperties properties, VulkanPhysicalDeviceRequirements* requirements) {
    if (requirements->device_extensions_count == 0)
        return true;

    u32 available_extensions_count = 0;
    KRAFT_VK_CHECK(vkEnumerateDeviceExtensionProperties(device, nullptr, &available_extensions_count, nullptr));

    if (available_extensions_count == 0) {
        KDEBUG("[CheckExtensionsSupport]: Skipping device %s because it has no extensions supported and some extensions are required", properties.deviceName);
        return false;
    }

    VkExtensionProperties* available_extensions = ArenaPushArray(arena, VkExtensionProperties, available_extensions_count);
    KRAFT_VK_CHECK(vkEnumerateDeviceExtensionProperties(device, nullptr, &available_extensions_count, available_extensions));

    int missing_extensions_count = 0;

    // Check extensions
    for (int j = 0; j < requirements->device_extensions_count; ++j) {
        bool        found = false;
        const char* extension_name = requirements->device_extensions[j];
        for (u32 k = 0; k < available_extensions_count; ++k) {
            if (strcmp(extension_name, available_extensions[k].extensionName) == 0) {
                found = true;
                break;
            }
        }

        if (!found) {
            KINFO("Device %s does not support a required extension %s", properties.deviceName, requirements->device_extensions[j]);
            missing_extensions_count++;
        }
    }

    ArenaPop(arena, sizeof(VkExtensionProperties) * available_extensions_count);
    if (missing_extensions_count > 0) {
        KINFO("Device %s skipped", properties.deviceName);
        return false;
    }

    return true;
}

void VulkanGetSwapchainSupportInfo(ArenaAllocator* arena, VkPhysicalDevice physical_device, VkSurfaceKHR surface, VulkanSwapchainSupportInfo* out) {
    MemZero(out, sizeof(VulkanSwapchainSupportInfo));

    // Surface capabilities
    KRAFT_VK_CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_device, surface, &out->surface_capabilities));

    // Suface formats
    if (!out->formats) {
        KRAFT_VK_CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device, surface, &out->format_count, 0));
        if (out->format_count > 0) {
            out->formats = ArenaPushArray(arena, VkSurfaceFormatKHR, out->format_count);
            KRAFT_VK_CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device, surface, &out->format_count, out->formats));
        }
    }

    // Present Modes
    if (!out->present_modes) {
        KRAFT_VK_CHECK(vkGetPhysicalDeviceSurfacePresentModesKHR(physical_device, surface, &out->present_mode_count, 0));
        if (out->present_mode_count > 0) {
            out->present_modes = ArenaPushArray(arena, VkPresentModeKHR, out->present_mode_count);
            KRAFT_VK_CHECK(vkGetPhysicalDeviceSurfacePresentModesKHR(physical_device, surface, &out->present_mode_count, out->present_modes));
        }
    }
}

VkExtensionProperties* VulkanGetAvailableDeviceExtensions(VulkanPhysicalDevice device, u32* out_extension_count) {
    KRAFT_VK_CHECK(vkEnumerateDeviceExtensionProperties(device.handle, nullptr, out_extension_count, nullptr));
    if (out_extension_count == 0) {
        return nullptr;
    }

    VkExtensionProperties* out_extension_properties = nullptr;
    arrsetlen(out_extension_properties, *out_extension_count);
    KRAFT_VK_CHECK(vkEnumerateDeviceExtensionProperties(device.handle, nullptr, out_extension_count, out_extension_properties));

    return out_extension_properties;
}

bool VulkanDeviceSupportsExtension(VulkanPhysicalDevice device, const char* extension) {
    u32                    extensions_count = 0;
    VkExtensionProperties* available_extensions = VulkanGetAvailableDeviceExtensions(device, &extensions_count);

    for (u32 k = 0; k < extensions_count; ++k) {
        if (strcmp(extension, available_extensions[k].extensionName) == 0) {
            return true;
        }
    }

    arrfree(available_extensions);
    return false;
}

static const char* PhysicalDeviceTypeName(VkPhysicalDeviceType type) {
    switch (type) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:   return "discrete";
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return "integrated";
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:    return "virtual";
    case VK_PHYSICAL_DEVICE_TYPE_CPU:            return "CPU";
    default:                                     return "other";
    }
}

// How well a GPU matches the preference in `requirements`; the highest score is chosen
// A GPU of the preferred kind scores 1000; any other follows the order discrete, integrated, virtual, CPU
static i32 ScorePhysicalDevice(VkPhysicalDevice device, const VulkanPhysicalDeviceRequirements* requirements) {
    VkPhysicalDeviceIDProperties id_properties = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
    VkPhysicalDeviceProperties2  properties = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    properties.pNext = &id_properties;
    vkGetPhysicalDeviceProperties2(device, &properties);

    VkPhysicalDeviceType type = properties.properties.deviceType;
    switch (requirements->gpu_preference) {
    case GPU_PREFERENCE_INTEGRATED: {
        if (type == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
            return 1000;
        }
    } break;
    case GPU_PREFERENCE_DISPLAY: {
        if (requirements->has_display_luid && id_properties.deviceLUIDValid && MemCmp(id_properties.deviceLUID, requirements->display_luid, VK_LUID_SIZE) == 0) {
            return 1000;
        }
    } break;
    case GPU_PREFERENCE_SOFTWARE: {
        if (type == VK_PHYSICAL_DEVICE_TYPE_CPU) {
            return 1000;
        }
    } break;
    case GPU_PREFERENCE_DISCRETE: break;
    }

    switch (type) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:   return 400;
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return 300;
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:    return 200;
    case VK_PHYSICAL_DEVICE_TYPE_CPU:            return 100;
    default:                                     return 50;
    }
}

bool VulkanSelectPhysicalDevice(ArenaAllocator* arena, VulkanContext* context, VulkanPhysicalDeviceRequirements* requirements, VulkanPhysicalDevice* out = 0) {
    context->physical_device = {};

    u32 device_count = 0;
    KRAFT_VK_CHECK(vkEnumeratePhysicalDevices(context->instance, &device_count, nullptr));
    if (device_count <= 0) {
        KERROR("[VulkanSelectPhysicalDevice]: No vulkan capable physical devices found!");
        return false;
    }

    // The device lists are only needed here; `arena` keeps the chosen device's surface formats and present modes
    TempArena         scratch = ScratchBegin(&arena, 1);
    VkPhysicalDevice* physical_devices = ArenaPushArray(scratch.arena, VkPhysicalDevice, device_count);
    KRAFT_VK_CHECK(vkEnumeratePhysicalDevices(context->instance, &device_count, physical_devices));

    VulkanPhysicalDevice* suitable_physical_devices = ArenaPushArray(scratch.arena, VulkanPhysicalDevice, device_count);

    int suitable_physical_devices_count = 0;
    for (u32 i = 0; i < device_count; ++i) {
        VkPhysicalDevice           physical_device = physical_devices[i];
        VkPhysicalDeviceProperties properties = {};
        vkGetPhysicalDeviceProperties(physical_device, &properties);

        KDEBUG("[VulkanSelectPhysicalDevice]: Checking device %s", properties.deviceName);
        if (requirements->discrete_gpu && properties.deviceType != VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
            KDEBUG("[VulkanSelectPhysicalDevice]: Skipping device %s because device is not a discrete gpu and is required to be one", properties.deviceName);
            continue;
        }

        VkPhysicalDeviceFeatures features = {};
        vkGetPhysicalDeviceFeatures(physical_device, &features);

        VkPhysicalDeviceMemoryProperties memory_properties = {};
        vkGetPhysicalDeviceMemoryProperties(physical_device, &memory_properties);

        bool supports_device_local_host_visible = false;
        for (u32 i = 0; i < memory_properties.memoryTypeCount; ++i) {
            if (((memory_properties.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0) &&
                ((memory_properties.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0)) {
                supports_device_local_host_visible = true;
                break;
            }
        }

        VulkanQueueFamilyInfo queue_family_info = {-1};
        queue_family_info.graphics_queue_index = -1;
        queue_family_info.compute_queue_index = -1;
        queue_family_info.transfer_queue_index = -1;

        if (!CheckQueueSupport(arena, physical_device, properties, context->surface, requirements, &queue_family_info)) {
            continue;
        }

        if (!CheckExtensionsSupport(arena, physical_device, properties, requirements)) {
            continue;
        }

        VkFormat depth_buffer_format = VK_FORMAT_UNDEFINED;
        if (!CheckDepthFormatSupport(physical_device, properties, requirements, &depth_buffer_format)) {
            continue;
        }

        VulkanSwapchainSupportInfo swapchain_support_info = {};
        VulkanGetSwapchainSupportInfo(arena, physical_device, context->surface, &swapchain_support_info);
        if (!CheckSwapchainSupport(properties, swapchain_support_info)) {
            continue;
        }

        VulkanPhysicalDevice out_physical_device = {};
        out_physical_device.handle = physical_device;
        out_physical_device.properties = properties;
        out_physical_device.features = features;
        out_physical_device.memory_properties = memory_properties;
        out_physical_device.queue_family_info = queue_family_info;
        out_physical_device.depth_buffer_format = depth_buffer_format;
        out_physical_device.swapchain_support_info = swapchain_support_info;
        out_physical_device.supports_device_local_host_visible = supports_device_local_host_visible;

        suitable_physical_devices[suitable_physical_devices_count++] = out_physical_device;
    }

    if (suitable_physical_devices_count == 0) {
        KERROR("[VulkanSelectPhysicalDevice]: Failed to find a suitable physical device!");
        ScratchEnd(scratch);
        return false;
    }

    // The GPU that best matches the app's preference; the first one found wins a tie
    i32 best_score = -1;
    for (int i = 0; i < suitable_physical_devices_count; i++) {
        i32 score = ScorePhysicalDevice(suitable_physical_devices[i].handle, requirements);
        if (score > best_score) {
            best_score = score;
            context->physical_device = suitable_physical_devices[i];
        }
    }

    // Print some nice info about our physical device
    KINFO(
        "Selected device: %s (%s); %d of %d GPUs are suitable",
        context->physical_device.properties.deviceName,
        PhysicalDeviceTypeName(context->physical_device.properties.deviceType),
        suitable_physical_devices_count,
        device_count
    );

    KINFO(
        "Driver version: %d.%d.%d",
        VK_VERSION_MAJOR(context->physical_device.properties.driverVersion),
        VK_VERSION_MINOR(context->physical_device.properties.driverVersion),
        VK_VERSION_PATCH(context->physical_device.properties.driverVersion)
    );

    KINFO(
        "Vulkan API version: %d.%d.%d",
        VK_VERSION_MAJOR(context->physical_device.properties.apiVersion),
        VK_VERSION_MINOR(context->physical_device.properties.apiVersion),
        VK_VERSION_PATCH(context->physical_device.properties.apiVersion)
    );

    for (u32 i = 0; i < context->physical_device.memory_properties.memoryHeapCount; i++) {
        VkDeviceSize size = context->physical_device.memory_properties.memoryHeaps[i].size;
        f32          size_in_gib = ((f32)size) / 1024.f / 1024.f / 1024.f;

        if (context->physical_device.memory_properties.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
            KINFO("Local GPU memory: %.3f GiB", size_in_gib);
        } else {
            KINFO("Shared GPU memory: %.3f GiB", size_in_gib);
        }
    }

    if (out)
        *out = context->physical_device;

    ScratchEnd(scratch);

    return true;
}

void VulkanCreateLogicalDevice(ArenaAllocator* arena, VulkanContext* context, VulkanPhysicalDeviceRequirements* requirements, VulkanLogicalDevice* out = 0) {
    VulkanLogicalDevice logical_device = {};
    logical_device.physical_device = context->physical_device;
    context->logical_device = logical_device;

    u32                   indices[3] = {0};
    u32                   queue_create_info_count = 1; // We need at least 1 queue
    VulkanQueueFamilyInfo family_info = context->physical_device.queue_family_info;
    indices[0] = family_info.graphics_queue_index;

    // First we need to queue create infos for the required queues
    if (family_info.graphics_queue_index != family_info.compute_queue_index) {
        indices[queue_create_info_count] = family_info.compute_queue_index;
        queue_create_info_count++;
    }

    if (family_info.compute_queue_index != family_info.transfer_queue_index && family_info.graphics_queue_index != family_info.transfer_queue_index) {
        indices[queue_create_info_count] = family_info.transfer_queue_index;
        queue_create_info_count++;
    }

    if (family_info.present_queue_index != family_info.graphics_queue_index && family_info.present_queue_index != family_info.compute_queue_index &&
        family_info.present_queue_index != family_info.transfer_queue_index) {
        indices[queue_create_info_count] = family_info.present_queue_index;
        queue_create_info_count++;
    }

    VkDeviceQueueCreateInfo* queue_create_infos = ArenaPushArray(arena, VkDeviceQueueCreateInfo, queue_create_info_count);
    f32                      queue_priorities = 1.0f;

    for (u32 i = 0; i < queue_create_info_count; ++i) {
        // https://registry.khronos.org/vulkan/specs/1.3-extensions/html/vkspec.html#VkDeviceQueueCreateInfo
        queue_create_infos[i].sType = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queue_create_infos[i].flags = 0;
        queue_create_infos[i].pNext = 0;
        queue_create_infos[i].queueFamilyIndex = indices[i];
        queue_create_infos[i].queueCount = 1;
        queue_create_infos[i].pQueuePriorities = &queue_priorities;
    }

    // Device features to be requested
    // VkPhysicalDeviceFeatures FeatureRequests =
    // {
    //     .fillModeNonSolid = context->physical_device.features.fillModeNonSolid,
    //     .wideLines = context->physical_device.features.wideLines,
    // };

    VkPhysicalDeviceFeatures2 feature_requests2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    feature_requests2.features.fillModeNonSolid = context->physical_device.features.fillModeNonSolid;
    feature_requests2.features.wideLines = context->physical_device.features.wideLines;
    feature_requests2.features.fragmentStoresAndAtomics = true;
    feature_requests2.features.samplerAnisotropy = true;

    VkPhysicalDeviceVulkan11Features feature_requests11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
    VkPhysicalDeviceVulkan12Features feature_requests12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    feature_requests12.descriptorIndexing = true;
    feature_requests12.shaderSampledImageArrayNonUniformIndexing = true;
    feature_requests12.descriptorBindingSampledImageUpdateAfterBind = true;
    feature_requests12.descriptorBindingVariableDescriptorCount = true;
    feature_requests12.descriptorBindingPartiallyBound = true;
    feature_requests12.runtimeDescriptorArray = true;
    feature_requests12.scalarBlockLayout = true;
    feature_requests12.bufferDeviceAddress = true;
    // feature_requests12.descriptorBindingUpdateUnusedWhilePending = true;

    VkPhysicalDeviceVulkan13Features feature_requests13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    feature_requests13.dynamicRendering = true;
    feature_requests13.synchronization2 = true;

    // VkPhysicalDeviceSynchronization2Features SyncFeatures = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES };
    // SyncFeatures.synchronization2 = true;

    feature_requests2.pNext = &feature_requests11;
    feature_requests11.pNext = &feature_requests12;
    feature_requests12.pNext = &feature_requests13;
    // feature_requests13.pNext = &SyncFeatures;

    // As per the vulkan spec, if the device supports VK_KHR_portability_subset
    // then the extension must be included
    if (VulkanDeviceSupportsExtension(context->physical_device, "VK_KHR_portability_subset")) {
        requirements->device_extensions[requirements->device_extensions_count] = "VK_KHR_portability_subset";
        requirements->device_extensions_count++;
    }

    VkDeviceCreateInfo device_create_info = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    device_create_info.queueCreateInfoCount = queue_create_info_count;
    device_create_info.pQueueCreateInfos = queue_create_infos;
    // device_create_info.pEnabledFeatures        = &FeatureRequests;
    device_create_info.enabledExtensionCount = requirements->device_extensions_count;
    device_create_info.ppEnabledExtensionNames = requirements->device_extensions;
    device_create_info.pNext = &feature_requests2;

    KRAFT_VK_CHECK(vkCreateDevice(context->physical_device.handle, &device_create_info, context->allocation_callbacks, &context->logical_device.handle));

    ArenaPop(arena, sizeof(VkDeviceQueueCreateInfo) * queue_create_info_count);

    volkLoadDevice(context->logical_device.handle);

    KSUCCESS("[VulkanCreateLogicalDevice]: Successfully created VkDevice");

    // Grab the queues
    vkGetDeviceQueue(context->logical_device.handle, family_info.graphics_queue_index, 0, &context->logical_device.graphics_queue);
    vkGetDeviceQueue(context->logical_device.handle, family_info.compute_queue_index, 0, &context->logical_device.compute_queue);
    vkGetDeviceQueue(context->logical_device.handle, family_info.transfer_queue_index, 0, &context->logical_device.transfer_queue);
    vkGetDeviceQueue(context->logical_device.handle, family_info.present_queue_index, 0, &context->logical_device.present_queue);
    KDEBUG("[VulkanCreateLogicalDevice]: Required queues obtained");

    if (out)
        *out = context->logical_device;
}

void VulkanDestroyLogicalDevice(VulkanContext* context) {
    context->physical_device.queue_family_info = {0};

    vkDestroyDevice(context->logical_device.handle, context->allocation_callbacks);
    context->logical_device.handle = 0;
    context->physical_device.handle = 0;

    KDEBUG("[VulkanDestroyLogicalDevice]: Destroyed VkDevice");
}

//
// Images
//

void VulkanTransitionImageLayout(VulkanContext* context, VulkanCommandBuffer* cmd_buffer, VkImage image, VkImageLayout old_layout, VkImageLayout new_layout) {
    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.image = image;
    barrier.oldLayout = old_layout;
    barrier.newLayout = new_layout;
    barrier.srcQueueFamilyIndex = context->physical_device.queue_family_info.graphics_queue_index;
    barrier.dstQueueFamilyIndex = context->physical_device.queue_family_info.graphics_queue_index;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.layerCount = 1;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.baseMipLevel = 0;

    VkPipelineStageFlags src_stage;
    VkPipelineStageFlags dst_stage;

    if (old_layout == VK_IMAGE_LAYOUT_UNDEFINED && new_layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

        src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        dst_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    } else if (old_layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && new_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

        src_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        dst_stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    } else if (old_layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL && new_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

        src_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dst_stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    } else if (old_layout == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL && new_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        barrier.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

        src_stage = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        dst_stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    } else if (old_layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL && new_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

        src_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        dst_stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    } else if (old_layout == VK_IMAGE_LAYOUT_UNDEFINED && new_layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) {
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

        src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        dst_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    } else {
        KASSERTM(false, "Transition not supported");
        return;
    }

    vkCmdPipelineBarrier(cmd_buffer->resource, src_stage, dst_stage, 0, 0, 0, 0, 0, 1, &barrier);
}

//
// Swapchain
//

#define KRAFT_CLAMP(value, min, max) (value < min) ? value = min : (value > max ? max : value);

void VulkanCreateSwapchain(VulkanContext* context, u32 width, u32 height, bool enable_vsync, VulkanSwapchain* out = 0) {
    if (out)
        context->swapchain = *out;

    VkExtent2D extent = {width, height};

    // Query swapchain support info once more to get the most updated values
    // in case of window resize
    KRAFT_VK_CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(context->physical_device.handle, context->surface, &context->physical_device.swapchain_support_info.surface_capabilities));
    // VulkanGetSwapchainSupportInfo(context->physical_device.handle, context->surface, &context->physical_device.swapchain_support_info);

    // Find a suitable image format
    VulkanSwapchainSupportInfo info = context->physical_device.swapchain_support_info;
    // If only 1 format is present and that is VK_FORMAT_UNDEFINED, then this means
    // that there is no preferred format & we can choose any format we want
    if (info.format_count == 1 && info.formats[0].format == VK_FORMAT_UNDEFINED) {
        VkSurfaceFormatKHR format = {VK_FORMAT_R8G8B8A8_UNORM, info.formats[0].colorSpace};
        context->swapchain.image_format = format;
    } else {
        bool found = false;
        for (u32 i = 0; i < info.format_count; ++i) {
            VkSurfaceFormatKHR surface_format = info.formats[i];
            if ((surface_format.format == VK_FORMAT_R8G8B8A8_UNORM /*|| surface_format.format == VK_FORMAT_B8G8R8A8_UNORM*/) && surface_format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
                context->swapchain.image_format = surface_format;
                found = true;
                break;
            }
        }

        // Choose whatever is available
        if (!found) {
            context->swapchain.image_format = info.formats[0];
        }
    }

    // Present mode
    // Choose FIFO as default
    VkPresentModeKHR present_mode = VK_PRESENT_MODE_FIFO_KHR;
    VkPresentModeKHR preferred_present_mode = enable_vsync ? VK_PRESENT_MODE_FIFO_KHR : VK_PRESENT_MODE_MAILBOX_KHR;
    for (u32 i = 0; i < info.present_mode_count; ++i) {
        // If Mailbox presentation mode is supported, we want that
        if (info.present_modes[i] == preferred_present_mode) {
            present_mode = preferred_present_mode;
            break;
        }
    }

    // https://registry.khronos.org/vulkan/specs/1.3-extensions/html/vkspec.html#_surface_capabilities
    if (info.surface_capabilities.currentExtent.width != 0xFFFFFFFF) {
        extent = info.surface_capabilities.currentExtent;
    }

    // Ensure our extents are allowed by the GPU
    VkExtent2D min_extent = info.surface_capabilities.minImageExtent;
    VkExtent2D max_extent = info.surface_capabilities.maxImageExtent;
    extent.width = KRAFT_CLAMP(extent.width, min_extent.width, max_extent.width);
    extent.height = KRAFT_CLAMP(extent.height, min_extent.height, max_extent.height);

    // Write back the updated framebuffer width and height
    context->framebuffer_width = extent.width;
    context->framebuffer_height = extent.height;

    context->swapchain.image_count = info.surface_capabilities.minImageCount + 1;
    if (info.surface_capabilities.maxImageCount > 0 && context->swapchain.image_count > info.surface_capabilities.maxImageCount) {
        context->swapchain.image_count = info.surface_capabilities.maxImageCount;
    }

    context->swapchain.max_frames_in_flight = context->swapchain.image_count - 1;

    VkSwapchainCreateInfoKHR swapchain_create_info = {};
    swapchain_create_info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    swapchain_create_info.surface = context->surface;
    swapchain_create_info.imageExtent = extent;
    swapchain_create_info.imageFormat = context->swapchain.image_format.format;
    swapchain_create_info.imageColorSpace = context->swapchain.image_format.colorSpace;
    swapchain_create_info.imageArrayLayers = 1;
    swapchain_create_info.minImageCount = context->swapchain.image_count;
    swapchain_create_info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;

    // Frames are read back as 4 bytes a pixel, so only those formats can be captured
    VkFormat format = context->swapchain.image_format.format;
    bool     readable_format = format == VK_FORMAT_R8G8B8A8_UNORM || format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB;
    context->swapchain.capturable = context->options->allow_frame_capture && readable_format && (info.surface_capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    if (context->swapchain.capturable) {
        swapchain_create_info.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    }
    swapchain_create_info.preTransform = info.surface_capabilities.currentTransform;
    swapchain_create_info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    swapchain_create_info.presentMode = present_mode;
    swapchain_create_info.clipped = VK_TRUE;
    swapchain_create_info.oldSwapchain = VK_NULL_HANDLE;

    const u32 queue_family_indices[2] = {(u32)context->physical_device.queue_family_info.graphics_queue_index, (u32)context->physical_device.queue_family_info.present_queue_index};

    if (context->physical_device.queue_family_info.graphics_queue_index != context->physical_device.queue_family_info.present_queue_index) {
        swapchain_create_info.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
        swapchain_create_info.queueFamilyIndexCount = 2;
        swapchain_create_info.pQueueFamilyIndices = queue_family_indices;
    } else {
        swapchain_create_info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    }

    KRAFT_VK_CHECK(vkCreateSwapchainKHR(context->logical_device.handle, &swapchain_create_info, context->allocation_callbacks, &context->swapchain.resource));

    context->swapchain.image_count = 0;
    KRAFT_VK_CHECK(vkGetSwapchainImagesKHR(context->logical_device.handle, context->swapchain.resource, &context->swapchain.image_count, 0));
    // TODO: Need a "renderer config" to actually set the required/max swapchain images
    context->swapchain.image_count = (context->swapchain.image_count > 3 ? 3 : context->swapchain.image_count);

    // Grab the images from the swapchain
    KRAFT_VK_CHECK(vkGetSwapchainImagesKHR(context->logical_device.handle, context->swapchain.resource, &context->swapchain.image_count, context->swapchain.images));

    // Create Image views
    for (u32 i = 0; i < context->swapchain.image_count; ++i) {
        VkImageViewCreateInfo info = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        info.image = context->swapchain.images[i];
        info.viewType = VK_IMAGE_VIEW_TYPE_2D;
        info.format = context->swapchain.image_format.format;
        info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        info.subresourceRange.baseMipLevel = 0;
        info.subresourceRange.levelCount = 1;
        info.subresourceRange.baseArrayLayer = 0;
        info.subresourceRange.layerCount = 1;

        KRAFT_VK_CHECK(vkCreateImageView(context->logical_device.handle, &info, context->allocation_callbacks, &context->swapchain.image_views[i]));
    }

    // Convert depth format
    Format::Enum depth_buffer_format = Format::Count;
    if (context->physical_device.depth_buffer_format != VK_FORMAT_UNDEFINED) {
        switch (context->physical_device.depth_buffer_format) {
        case VK_FORMAT_D16_UNORM:          depth_buffer_format = Format::D16_UNORM; break;
        case VK_FORMAT_D32_SFLOAT:         depth_buffer_format = Format::D32_SFLOAT; break;
        case VK_FORMAT_D16_UNORM_S8_UINT:  depth_buffer_format = Format::D16_UNORM_S8_UINT; break;
        case VK_FORMAT_D24_UNORM_S8_UINT:  depth_buffer_format = Format::D24_UNORM_S8_UINT; break;
        case VK_FORMAT_D32_SFLOAT_S8_UINT: depth_buffer_format = Format::D32_SFLOAT_S8_UINT; break;
        default:                           KFATAL("Unsupported depth buffer format %d", context->physical_device.depth_buffer_format);
        }
    }

    TextureSampleCountFlags sample_count = TEXTURE_SAMPLE_COUNT_FLAGS_1;

    // MSAA
    // Figure out the sample count and create the required targets
    {
        u8                 requested = context->options->msaa_samples;
        VkSampleCountFlags supported = context->physical_device.properties.limits.framebufferColorSampleCounts & context->physical_device.properties.limits.framebufferDepthSampleCounts;

        VkSampleCountFlagBits msaa = VK_SAMPLE_COUNT_1_BIT;
        if (requested >= 8 && (supported & VK_SAMPLE_COUNT_8_BIT))
            msaa = VK_SAMPLE_COUNT_8_BIT;
        else if (requested >= 4 && (supported & VK_SAMPLE_COUNT_4_BIT))
            msaa = VK_SAMPLE_COUNT_4_BIT;
        else if (requested >= 2 && (supported & VK_SAMPLE_COUNT_2_BIT))
            msaa = VK_SAMPLE_COUNT_2_BIT;

        context->swapchain.msaa_sample_count = msaa;

        if (msaa != VK_SAMPLE_COUNT_1_BIT) {
            if (msaa == VK_SAMPLE_COUNT_2_BIT)
                sample_count = TEXTURE_SAMPLE_COUNT_FLAGS_2;
            else if (msaa == VK_SAMPLE_COUNT_4_BIT)
                sample_count = TEXTURE_SAMPLE_COUNT_FLAGS_4;
            else if (msaa == VK_SAMPLE_COUNT_8_BIT)
                sample_count = TEXTURE_SAMPLE_COUNT_FLAGS_8;

            context->swapchain.msaa_color_attachment = ResourceManager->CreateTexture({
                .DebugName = "MSAA-Color",
                .Dimensions = {(f32)extent.width, (f32)extent.height, 1, 4},
                .Format = Format::RGBA8_UNORM,
                .Usage = (u64)(TextureUsageFlags::TEXTURE_USAGE_FLAGS_COLOR_ATTACHMENT | TextureUsageFlags::TEXTURE_USAGE_FLAGS_TRANSIENT_ATTACHMENT),
                .SampleCount = sample_count,
            });

            KINFO("[VulkanCreateSwapchain]: MSAA enabled with %dx samples", (int)msaa);
        }
    }

    // Figure out the right depth format
    if (depth_buffer_format != Format::Count) {
        if (context->swapchain.msaa_sample_count == VK_SAMPLE_COUNT_1_BIT) {
            context->swapchain.depth_attachment = ResourceManager->CreateTexture({
                .DebugName = "Swapchain-Depth",
                .Dimensions = {(f32)extent.width, (f32)extent.height, 1, 4},
                .Format = depth_buffer_format,
                .Usage = TextureUsageFlags::TEXTURE_USAGE_FLAGS_DEPTH_STENCIL_ATTACHMENT,
            });
        } else {
            context->swapchain.depth_attachment = ResourceManager->CreateTexture({
                .DebugName = "MSAA-Depth",
                .Dimensions = {(f32)extent.width, (f32)extent.height, 1, 4},
                .Format = depth_buffer_format,
                .Usage = TextureUsageFlags::TEXTURE_USAGE_FLAGS_DEPTH_STENCIL_ATTACHMENT,
                .SampleCount = sample_count,
            });
        }
    }

    KSUCCESS("[VulkanCreateSwapchain]: Swapchain created successfully!");
}

void VulkanDestroySwapchain(VulkanContext* context) {
    vkDeviceWaitIdle(context->logical_device.handle);
    for (u32 i = 0; i < context->swapchain.image_count; ++i) {
        vkDestroyImageView(context->logical_device.handle, context->swapchain.image_views[i], context->allocation_callbacks);
        context->swapchain.image_views[i] = 0;
    }

    // ResourceManager->DestroyTexture(context->swapchain.depth_attachment);

    vkDestroySwapchainKHR(context->logical_device.handle, context->swapchain.resource, context->allocation_callbacks);
}

void VulkanRecreateSwapchain(VulkanContext* context) {
    VulkanDestroySwapchain(context);
    VulkanCreateSwapchain(context, context->framebuffer_width, context->framebuffer_height, context->options->vsync);
}

bool VulkanAcquireNextImageIndex(VulkanContext* context, u64 timeout_nanoseconds, VkSemaphore image_available_semaphore, VkFence fence, u32* out) {
    VkResult result = vkAcquireNextImageKHR(context->logical_device.handle, context->swapchain.resource, timeout_nanoseconds, image_available_semaphore, fence, out);
    if (result == VK_ERROR_OUT_OF_DATE_KHR) {
        VulkanRecreateSwapchain(context);
        return false;
    } else if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
        KERROR("[VulkanAcquireNextImageIndex]: Failed to acquire swapchain image");
        return false;
    }

    return true;
}

//
// Command buffers
//

void VulkanBeginCommandBuffer(VulkanCommandBuffer* buffer, bool single_use, bool render_pass_continue, bool simultaneous_use) {
    VkCommandBufferBeginInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    info.flags = 0;

    if (single_use) {
        info.flags |= VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    }

    if (render_pass_continue) {
        info.flags |= VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;
    }

    if (simultaneous_use) {
        info.flags |= VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT;
    }

    KRAFT_VK_CHECK(vkBeginCommandBuffer(buffer->resource, &info));
    buffer->state = VULKAN_COMMAND_BUFFER_STATE_RECORDING;
}

void VulkanEndCommandBuffer(VulkanCommandBuffer* buffer) {
    KRAFT_VK_CHECK(vkEndCommandBuffer(buffer->resource));
    buffer->state = VULKAN_COMMAND_BUFFER_STATE_RECORDING_ENDED;
}

void VulkanSetCommandBufferSubmitted(VulkanCommandBuffer* buffer) {
    buffer->state = VULKAN_COMMAND_BUFFER_STATE_SUBMITTED;
}

void VulkanResetCommandBuffer(VulkanCommandBuffer* buffer) {
    buffer->state = VULKAN_COMMAND_BUFFER_STATE_READY;
}

// Ends recording on a command buffer, submits it to the given queue and waits until the queue is idle
// The command buffer isn't freed
void VulkanEndAndSubmitSingleUseCommandBuffer(VulkanContext* context, VkCommandPool pool, VulkanCommandBuffer* buffer, VkQueue queue) {
    // End the command buffer
    VulkanEndCommandBuffer(buffer);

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

//
// Fences
//

void VulkanCreateFence(VulkanContext* context, bool signalled, VulkanFence* out) {
    VkFenceCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    info.flags = signalled ? VK_FENCE_CREATE_SIGNALED_BIT : 0;

    out->signalled = signalled;
    KRAFT_VK_CHECK(vkCreateFence(context->logical_device.handle, &info, context->allocation_callbacks, &out->handle));
}

void VulkanDestroyFence(VulkanContext* context, VulkanFence* fence) {
    if (fence->handle) {
        vkDestroyFence(context->logical_device.handle, fence->handle, context->allocation_callbacks);
    }

    fence->handle = 0;
    fence->signalled = false;
}

void VulkanResetFence(VulkanContext* context, VulkanFence* fence) {
    KRAFT_VK_CHECK(vkResetFences(context->logical_device.handle, 1, &fence->handle));
    fence->signalled = false;
}

bool VulkanWaitForFence(VulkanContext* context, VulkanFence* fence, u64 timeout_ns) {
    if (fence->signalled) {
        return true;
    }

    VkResult result = vkWaitForFences(context->logical_device.handle, 1, &fence->handle, VK_TRUE, timeout_ns);
    switch (result) {
    case VK_SUCCESS: {
        fence->signalled = true;
        return true;
    } break;
    case VK_TIMEOUT: {
        KWARN("[VulkanFenceWait]: VK_TIMEOUT");
    } break;
    case VK_ERROR_DEVICE_LOST: {
        KERROR("[VulkanFenceWait]: VK_ERROR_DEVICE_LOST");
    } break;
    case VK_ERROR_OUT_OF_HOST_MEMORY: {
        KERROR("[VulkanFenceWait]: VK_ERROR_OUT_OF_HOST_MEMORY");
    } break;
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: {
        KERROR("[VulkanFenceWait]: VK_ERROR_OUT_OF_DEVICE_MEMORY");
    } break;
    default: {
        KERROR("[VulkanFenceWait]: Unknown error %d", result);
    }
    }

    return false;
}

//
// Render passes
//

void VulkanCreateRenderPass(VulkanContext* context, vec4 color, vec4 rect, f32 depth, u32 stencil, VulkanRenderPass* out, bool swapchain_target, const char* debug_name) {
    out->color = color;
    out->rect = rect;
    out->depth = depth;
    out->stencil = stencil;

    bool                    depth_attachment_required = (context->physical_device.depth_buffer_format != VK_FORMAT_UNDEFINED);
    u32                     attachment_count = 1;
    VkAttachmentDescription attachment_descriptions[2] = {};

    VkAttachmentDescription color_attachment = {};
    color_attachment.format = context->swapchain.image_format.format;
    color_attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color_attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color_attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color_attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color_attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    color_attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    color_attachment.finalLayout = swapchain_target ? VK_IMAGE_LAYOUT_PRESENT_SRC_KHR : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    color_attachment.flags = 0;
    attachment_descriptions[0] = color_attachment;

    VkAttachmentReference color_attachment_ref;
    color_attachment_ref.attachment = 0;
    color_attachment_ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentDescription depth_attachment = {};
    depth_attachment.format = context->physical_device.depth_buffer_format;
    depth_attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth_attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    depth_attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth_attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth_attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    depth_attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    depth_attachment.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth_attachment.flags = 0;

    VkAttachmentReference depth_attachment_ref;
    depth_attachment_ref.attachment = 1;
    depth_attachment_ref.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkSubpassDescription subpass = {};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &color_attachment_ref;
    if (depth_attachment_required) {
        subpass.pDepthStencilAttachment = &depth_attachment_ref;
        attachment_descriptions[1] = depth_attachment;
        attachment_count++;
    }

    int                 subpass_dependencies_count = 0;
    VkSubpassDependency dependencies[5];
    if (swapchain_target) {
        VkSubpassDependency color_pass_dependency = {
            .srcSubpass = VK_SUBPASS_EXTERNAL,
            .dstSubpass = 0,
            .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            .srcAccessMask = 0,
            .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .dependencyFlags = 0,
        };

        dependencies[subpass_dependencies_count++] = color_pass_dependency;

        // https://github.com/KhronosGroup/Vulkan-Docs/wiki/Synchronization-Examples#first-render-pass-writes-to-a-depth-attachment-second-render-pass-re-uses-the-same-depth-attachment
        VkSubpassDependency depth_pass_dependency = {
            .srcSubpass = VK_SUBPASS_EXTERNAL,
            .dstSubpass = 0,
            .srcStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, // Both stages might have access the depth-buffer, so need both in src/dstStageMask
            .dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            .dependencyFlags = 0,
        };

        dependencies[subpass_dependencies_count++] = depth_pass_dependency;
    } else {
        VkSubpassDependency color_pass_dependency_1 = {
            .srcSubpass = VK_SUBPASS_EXTERNAL,
            .dstSubpass = 0,
            .srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            .srcAccessMask = VK_ACCESS_NONE_KHR,
            .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            .dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT,
        };

        VkSubpassDependency color_passdependency_2 = {
            .srcSubpass = 0,
            .dstSubpass = VK_SUBPASS_EXTERNAL,
            .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT,
            .dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT,
        };

        VkSubpassDependency depth_pass_dependency_1;
        depth_pass_dependency_1.srcSubpass = VK_SUBPASS_EXTERNAL;
        depth_pass_dependency_1.dstSubpass = 0;
        depth_pass_dependency_1.srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        depth_pass_dependency_1.dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        depth_pass_dependency_1.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        depth_pass_dependency_1.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        depth_pass_dependency_1.dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;

        VkSubpassDependency depth_pass_dependency_2;
        depth_pass_dependency_2.srcSubpass = 0;
        depth_pass_dependency_2.dstSubpass = VK_SUBPASS_EXTERNAL;
        depth_pass_dependency_2.srcStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        depth_pass_dependency_2.dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        depth_pass_dependency_2.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        depth_pass_dependency_2.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        depth_pass_dependency_2.dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;

        dependencies[subpass_dependencies_count++] = color_pass_dependency_1;
        dependencies[subpass_dependencies_count++] = color_passdependency_2;
        dependencies[subpass_dependencies_count++] = depth_pass_dependency_1;
        dependencies[subpass_dependencies_count++] = depth_pass_dependency_2;
    }

    VkRenderPassCreateInfo create_info = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    create_info.attachmentCount = attachment_count;
    create_info.pAttachments = attachment_descriptions;
    create_info.dependencyCount = subpass_dependencies_count;
    create_info.pDependencies = dependencies;
    create_info.subpassCount = 1;
    create_info.pSubpasses = &subpass;

    KRAFT_VK_CHECK(vkCreateRenderPass(context->logical_device.handle, &create_info, context->allocation_callbacks, &out->handle));
    KRAFT_RENDERER_SET_OBJECT_NAME(out->handle, VK_OBJECT_TYPE_RENDER_PASS, debug_name);
}

void VulkanBeginRenderPass(VulkanCommandBuffer* cmd_buf, VulkanRenderPass* pass, VkFramebuffer framebuffer, VkSubpassContents contents) {
    VkRenderPassBeginInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    info.framebuffer = framebuffer;
    info.renderPass = pass->handle;
    info.renderArea.offset.x = (i32)pass->rect.x;
    info.renderArea.offset.y = (i32)pass->rect.y;
    info.renderArea.extent.width = (u32)pass->rect.z;
    info.renderArea.extent.height = (u32)pass->rect.w;

    VkClearValue clear_values[2];
    clear_values[0].color.float32[0] = pass->color.r;
    clear_values[0].color.float32[1] = pass->color.g;
    clear_values[0].color.float32[2] = pass->color.b;
    clear_values[0].color.float32[3] = pass->color.a;
    clear_values[1].depthStencil.depth = pass->depth;
    clear_values[1].depthStencil.stencil = pass->stencil;

    info.clearValueCount = 2;
    info.pClearValues = clear_values;

    vkCmdBeginRenderPass(cmd_buf->resource, &info, contents);
    cmd_buf->state = VULKAN_COMMAND_BUFFER_STATE_IN_RENDER_PASS;
}

void VulkanEndRenderPass(VulkanCommandBuffer* cmd_buf, VulkanRenderPass* pass) {
    vkCmdEndRenderPass(cmd_buf->resource);
    cmd_buf->state = VULKAN_COMMAND_BUFFER_STATE_RECORDING;
}

void VulkanDestroyRenderPass(VulkanContext* context, VulkanRenderPass* pass) {
    if (pass && pass->handle) {
        vkDestroyRenderPass(context->logical_device.handle, pass->handle, context->allocation_callbacks);
        pass->handle = 0;
    }
}

//
// Framebuffers
//

void VulkanCreateFramebuffer(VulkanContext* context, u32 width, u32 height, VulkanRenderPass* render_pass, VkImageView* attachments, u32 attachment_count, VulkanFramebuffer* out) {
    out->attachment_count = attachment_count;
    CreateArray(out->attachments, out->attachment_count);
    for (u32 i = 0; i < out->attachment_count; ++i) {
        out->attachments[i] = attachments[i];
    }

    out->width = width;
    out->height = height;

    VkFramebufferCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    info.attachmentCount = out->attachment_count;
    info.pAttachments = out->attachments;
    info.width = width;
    info.height = height;
    info.renderPass = render_pass->handle;
    info.layers = 1;

    KRAFT_VK_CHECK(vkCreateFramebuffer(context->logical_device.handle, &info, context->allocation_callbacks, &out->handle));
}

void VulkanDestroyFramebuffer(VulkanContext* context, VulkanFramebuffer* framebuffer) {
    vkDestroyFramebuffer(context->logical_device.handle, framebuffer->handle, context->allocation_callbacks);
    DestroyArray(framebuffer->attachments);

    framebuffer->attachment_count = 0;
    framebuffer->handle = 0;
    framebuffer->width = 0;
    framebuffer->height = 0;
}

//
// Backend
//

#ifdef KRAFT_RENDERER_DEBUG
// PFN_vkDebugMarkerSetObjectTagEXT vkDebugMarkerSetObjectTag;
PFN_vkSetDebugUtilsObjectNameEXT g_vk_set_debug_utils_object_name;
// PFN_vkCmdDebugMarkerBeginEXT vkCmdDebugMarkerBegin;
// PFN_vkCmdDebugMarkerEndEXT vkCmdDebugMarkerEnd;
// PFN_vkCmdDebugMarkerInsertEXT vkCmdDebugMarkerInsert;
static VkBool32 DebugUtilsMessenger(VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT types, const VkDebugUtilsMessengerCallbackDataEXT* callback_data, void* user_data);

static void SetObjectName(u64 object, VkObjectType type, const char* name);
#endif

static struct ResourceManager* g_resource_manager = nullptr;
static VulkanContext           g_context = {};

VulkanContext* VulkanRendererBackend::Context() {
    return &g_context;
}

void VulkanRendererBackend::SetDeviceData(GPUDevice* device) {
    VkPhysicalDeviceProperties* device_properties = &g_context.physical_device.properties;
    device->min_storage_buffer_alignment = device_properties->limits.minStorageBufferOffsetAlignment;
    device->min_uniform_buffer_alignment = device_properties->limits.minUniformBufferOffsetAlignment;
    device->supports_device_local_host_visible = g_context.physical_device.supports_device_local_host_visible;
}

static bool CreateBuffers();
static void CreateCommandBuffers();
static void DestroyCommandBuffers();
static void ImageBarrier(VkImage image, VkDependencyFlags dependency_flags, VulkanImageBarrierDescription description);

#if !KRAFT_ENABLE_VK_DYNAMIC_RENDERING
static void CreateFramebuffers(VulkanSwapchain* swapchain, VulkanRenderPass* render_pass);
static void DestroyFramebuffers(VulkanSwapchain* swapchain);
#endif

struct VulkanRendererBackendState
{
    VkCommandBuffer buffers_to_submit[16];
    u32             buffers_to_submit_num = 0;
} g_backend_state;

// Whether the Vulkan loader offers the instance extension `name`
static bool InstanceHasExtension(const char* name) {
    u32 count = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);

    TempArena              scratch = ScratchBegin(nullptr, 0);
    VkExtensionProperties* properties = ArenaPushArray(scratch.arena, VkExtensionProperties, count);
    vkEnumerateInstanceExtensionProperties(nullptr, &count, properties);

    bool found = false;
    for (u32 i = 0; i < count && !found; i++) {
        found = strcmp(properties[i].extensionName, name) == 0;
    }

    ScratchEnd(scratch);
    return found;
}

// Whether the instance layer `name` is installed
static bool InstanceHasLayer(const char* name) {
    u32 count = 0;
    vkEnumerateInstanceLayerProperties(&count, nullptr);

    TempArena          scratch = ScratchBegin(nullptr, 0);
    VkLayerProperties* properties = ArenaPushArray(scratch.arena, VkLayerProperties, count);
    vkEnumerateInstanceLayerProperties(&count, properties);

    bool found = false;
    for (u32 i = 0; i < count && !found; i++) {
        found = strcmp(properties[i].layerName, name) == 0;
    }

    ScratchEnd(scratch);
    return found;
}

// Destroys the debug messenger, the surface and the instance, whichever exist
// Call it after the logical device is gone; Init also calls it when it gives up before making one
static void DestroyInstance() {
#ifdef KRAFT_RENDERER_DEBUG
    if (g_context.debug_messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT destroy_messenger = (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(g_context.instance, "vkDestroyDebugUtilsMessengerEXT");
        if (destroy_messenger) {
            destroy_messenger(g_context.instance, g_context.debug_messenger, g_context.allocation_callbacks);
        }

        g_context.debug_messenger = 0;
    }
#endif

    if (g_context.surface) {
        vkDestroySurfaceKHR(g_context.instance, g_context.surface, g_context.allocation_callbacks);
        g_context.surface = 0;
    }

    if (g_context.instance) {
        vkDestroyInstance(g_context.instance, g_context.allocation_callbacks);
        g_context.instance = 0;
    }
}

// Creates the instance, and in debug builds the debug messenger
// Logs and returns false when vkCreateInstance fails, with g_context.instance left null
static bool CreateInstance() {
    VkApplicationInfo app_info = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app_info.apiVersion = VK_API_VERSION_1_3;
    app_info.pApplicationName = "kraft_vk_app";
    app_info.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    app_info.pEngineName = "kraft_vk_engine";
    app_info.engineVersion = VK_MAKE_VERSION(0, 1, 0);

    VkInstanceCreateInfo instance_create_info = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    instance_create_info.pApplicationInfo = &app_info;
    instance_create_info.flags = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;

    // Instance level extensions
    const char* instance_extensions[8];
    u32         instance_extension_count = 0;
    instance_extensions[instance_extension_count++] = VK_KHR_SURFACE_EXTENSION_NAME;
    instance_extensions[instance_extension_count++] = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
    instance_extensions[instance_extension_count++] = VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME;
#if defined(KRAFT_PLATFORM_WINDOWS)
    instance_extensions[instance_extension_count++] = "VK_KHR_win32_surface";
#elif defined(KRAFT_PLATFORM_MACOS)
    instance_extensions[instance_extension_count++] = "VK_EXT_metal_surface";
#elif defined(KRAFT_PLATFORM_LINUX)
    instance_extensions[instance_extension_count++] = "VK_KHR_xcb_surface";
#endif

    const char* instance_layers[1];
    u32         instance_layer_count = 0;

#ifdef KRAFT_RENDERER_DEBUG
    // The validation layer comes with the Vulkan SDK; without it the renderer still starts, unvalidated
    if (InstanceHasLayer("VK_LAYER_KHRONOS_validation")) {
        instance_layers[instance_layer_count++] = "VK_LAYER_KHRONOS_validation";
    } else {
        KWARN("[VulkanRendererBackend::Init]: VK_LAYER_KHRONOS_validation isn't installed, so Vulkan calls won't be validated");
    }

    // Debug utils deliver validation messages and name objects for graphics debuggers
    bool has_debug_utils = InstanceHasExtension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    if (has_debug_utils) {
        instance_extensions[instance_extension_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    }
#endif

    KINFO("[VulkanRendererBackend::Init]: Instance extensions:");
    for (u32 i = 0; i < instance_extension_count; ++i) {
        KINFO("[VulkanRendererBackend::Init]: %s", instance_extensions[i]);
    }

    instance_create_info.enabledExtensionCount = instance_extension_count;
    instance_create_info.ppEnabledExtensionNames = instance_extensions;
    instance_create_info.enabledLayerCount = instance_layer_count;
    instance_create_info.ppEnabledLayerNames = instance_layers;

    VkResult result = vkCreateInstance(&instance_create_info, g_context.allocation_callbacks, &g_context.instance);
    if (result != VK_SUCCESS) {
        KERROR("[VulkanRendererBackend::Init]: vkCreateInstance failed with %d", result);
        g_context.instance = 0;
        return false;
    }

    volkLoadInstance(g_context.instance);

#ifdef KRAFT_RENDERER_DEBUG
    if (has_debug_utils) {
        // Setup vulkan debug callback messenger
        u32 log_level = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT;

        VkDebugUtilsMessengerCreateInfoEXT debug_utils_messenger_create_info = {VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        debug_utils_messenger_create_info.messageSeverity = log_level;
        debug_utils_messenger_create_info.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        debug_utils_messenger_create_info.pfnUserCallback = DebugUtilsMessenger;
        debug_utils_messenger_create_info.pUserData = 0;

        PFN_vkCreateDebugUtilsMessengerEXT create_messenger = (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(g_context.instance, "vkCreateDebugUtilsMessengerEXT");
        result =
            create_messenger ? create_messenger(g_context.instance, &debug_utils_messenger_create_info, g_context.allocation_callbacks, &g_context.debug_messenger) : VK_ERROR_EXTENSION_NOT_PRESENT;
        if (result != VK_SUCCESS) {
            KWARN("Couldn't create the debug messenger (%d), so validation messages won't be logged", result);
            g_context.debug_messenger = 0;
        }

        g_vk_set_debug_utils_object_name = (PFN_vkSetDebugUtilsObjectNameEXT)vkGetInstanceProcAddr(g_context.instance, "vkSetDebugUtilsObjectNameEXT");
        g_context.SetObjectName = SetObjectName;
    }
#endif

    return true;
}

// Creates the surface for the platform window
// Logs and returns false when it fails, with g_context.surface left null
static bool CreateWindowSurface() {
    GLFWwindow* window = Platform::GetWindow()->PlatformWindowHandle;
    VkResult    result = glfwCreateWindowSurface(g_context.instance, window, g_context.allocation_callbacks, &g_context.surface);
    if (result != VK_SUCCESS) {
        KERROR("Couldn't create a surface for the window (%d)", result);
        g_context.surface = 0;
        return false;
    }

    KSUCCESS("Successfully created VkSurface");
    return true;
}

#if defined(KRAFT_PLATFORM_WINDOWS)
// The most Vulkan drivers looked at when finding which one serves the preferred GPU
#define KRAFT_VULKAN_MAX_DRIVERS 16

// Finds the LUID of the GPU whose outputs include the monitor the window is on
// Returns false when no GPU claims that monitor
static bool FindDisplayAdapterLuid(u8 out_luid[VK_LUID_SIZE]) {
    HWND     window = glfwGetWin32Window(Platform::GetWindow()->PlatformWindowHandle);
    HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);

    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory))) {
        return false;
    }

    bool           found = false;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT adapter_index = 0; !found && factory->EnumAdapters1(adapter_index, &adapter) != DXGI_ERROR_NOT_FOUND; adapter_index++) {
        IDXGIOutput* output = nullptr;
        for (UINT output_index = 0; !found && adapter->EnumOutputs(output_index, &output) != DXGI_ERROR_NOT_FOUND; output_index++) {
            DXGI_OUTPUT_DESC   output_desc = {};
            DXGI_ADAPTER_DESC1 adapter_desc = {};
            if (SUCCEEDED(output->GetDesc(&output_desc)) && output_desc.Monitor == monitor && SUCCEEDED(adapter->GetDesc1(&adapter_desc))) {
                MemCpy(out_luid, &adapter_desc.AdapterLuid, VK_LUID_SIZE);
                found = true;
            }

            output->Release();
        }

        adapter->Release();
    }

    factory->Release();
    return found;
}

// Adds the manifests of the drivers listed under a Khronos registry key, skipping duplicates
// Drivers installed by an installer are listed here; a value of 0 means the driver is enabled
static u32 CollectKhronosDriverManifests(ArenaAllocator* arena, HKEY root, String8* manifests, u32 count, u32 capacity) {
    HKEY key = nullptr;
    if (RegOpenKeyExA(root, "SOFTWARE\\Khronos\\Vulkan\\Drivers", 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return count;
    }

    for (DWORD index = 0; count < capacity; index++) {
        char  name[1024];
        DWORD name_length = sizeof(name);
        DWORD type = 0;
        u8    data[8];
        DWORD data_size = sizeof(data);
        if (RegEnumValueA(key, index, name, &name_length, nullptr, &type, data, &data_size) != ERROR_SUCCESS) {
            break;
        }

        if (data_size == 4 && *(u32*)data != 0) {
            continue;
        }

        manifests[count++] = StringCopy(arena, String8FromPtrAndLength((u8*)name, name_length));
    }

    RegCloseKey(key);
    return count;
}

// Adds the manifests that display adapters name, skipping duplicates
// Drivers installed through the driver store register here, one subkey per adapter, with one path or several
static u32 CollectAdapterDriverManifests(ArenaAllocator* arena, String8* manifests, u32 count, u32 capacity) {
    HKEY class_key = nullptr;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e968-e325-11ce-bfc1-08002be10318}", 0, KEY_READ, &class_key) != ERROR_SUCCESS) {
        return count;
    }

    for (DWORD index = 0; count < capacity; index++) {
        char  subkey_name[256];
        DWORD subkey_length = sizeof(subkey_name);
        if (RegEnumKeyExA(class_key, index, subkey_name, &subkey_length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) {
            break;
        }

        HKEY adapter_key = nullptr;
        if (RegOpenKeyExA(class_key, subkey_name, 0, KEY_READ, &adapter_key) != ERROR_SUCCESS) {
            continue;
        }

        char  paths[2048] = {};
        DWORD paths_size = sizeof(paths) - 1;
        DWORD type = 0;
        if (RegQueryValueExA(adapter_key, "VulkanDriverName", nullptr, &type, (u8*)paths, &paths_size) == ERROR_SUCCESS) {
            u64 offset = 0;
            while (offset < paths_size && paths[offset] != 0 && count < capacity) {
                String8 path = String8FromCString(paths + offset);
                bool    listed = false;
                for (u32 existing = 0; existing < count && !listed; existing++) {
                    listed = StringEqual(manifests[existing], path);
                }

                if (!listed) {
                    manifests[count++] = StringCopy(arena, path);
                }

                offset += path.count + 1;
            }
        }

        RegCloseKey(adapter_key);
    }

    RegCloseKey(class_key);
    return count;
}

// Points the Vulkan loader at one driver manifest, or back at every installed driver when manifest is empty
// The loader reads VK_DRIVER_FILES each time an instance is created
static void SetVulkanDriverFilter(String8 manifest) {
    if (manifest.count == 0) {
        SetEnvironmentVariableA("VK_DRIVER_FILES", nullptr);
        return;
    }

    TempArena scratch = ScratchBegin(nullptr, 0);
    SetEnvironmentVariableA("VK_DRIVER_FILES", (const char*)StringCopy(scratch.arena, manifest).ptr);
    ScratchEnd(scratch);
}

// Reads the driver manifest remembered in the hint file at `path`
// The file holds the manifest's path on one line and the preference it was chosen for on the next
// Returns an empty string when there's no hint, it was chosen for another preference, or the manifest is gone
static String8 ReadVulkanDriverHint(ArenaAllocator* arena, String8 path, GpuPreference preference) {
    TempArena scratch = ScratchBegin(&arena, 1);
    String8   manifest = {};
    buffer    contents = fs::FileExists(path) ? fs::ReadAllBytes(scratch.arena, path) : buffer{};
    if (contents.ptr && contents.count > 2) {
        u64 split = 0;
        while (split < contents.count && contents.ptr[split] != '\n') {
            split++;
        }

        u32 stored_preference = split + 1 < contents.count ? (u32)(contents.ptr[split + 1] - '0') : 0xffffffff;
        if (stored_preference == (u32)preference && split > 0) {
            manifest = StringCopy(arena, String8FromPtrAndLength(contents.ptr, split));
        }
    }

    ScratchEnd(scratch);

    if (manifest.count > 0 && !fs::FileExists(manifest)) {
        manifest = {};
    }

    return manifest;
}

static void WriteVulkanDriverHint(String8 path, String8 manifest, GpuPreference preference) {
    TempArena      scratch = ScratchBegin(nullptr, 0);
    String8        contents = StringFormat(scratch.arena, "%S\n%u\n", manifest, (u32)preference);
    fs::FileHandle file = {};
    if (fs::OpenFile(path, fs::FILE_OPEN_MODE_WRITE, true, &file)) {
        fs::WriteFile(&file, contents.ptr, contents.count);
        fs::CloseFile(&file);
    } else {
        KWARN("[VulkanRendererBackend::Init]: Couldn't write the GPU driver hint to %S", path);
    }

    ScratchEnd(scratch);
}

// Finds the driver whose GPU scores best for the preference in `requirements`, with a throwaway instance per driver
// Scores on device type and LUID alone, since there's no surface yet; Init still checks the GPU can draw to the window
// Returns an empty string when there's at most one driver, since there's nothing to choose between
static String8 DiscoverVulkanDriverManifest(ArenaAllocator* arena, const VulkanPhysicalDeviceRequirements* requirements) {
    TempArena scratch = ScratchBegin(&arena, 1);
    String8   manifests[KRAFT_VULKAN_MAX_DRIVERS];
    u32       manifest_count = CollectKhronosDriverManifests(scratch.arena, HKEY_LOCAL_MACHINE, manifests, 0, KRAFT_VULKAN_MAX_DRIVERS);
    manifest_count = CollectKhronosDriverManifests(scratch.arena, HKEY_CURRENT_USER, manifests, manifest_count, KRAFT_VULKAN_MAX_DRIVERS);
    manifest_count = CollectAdapterDriverManifests(scratch.arena, manifests, manifest_count, KRAFT_VULKAN_MAX_DRIVERS);

    String8 best = {};
    i32     best_score = -1;
    for (u32 i = 0; manifest_count > 1 && i < manifest_count; i++) {
        SetVulkanDriverFilter(manifests[i]);

        VkApplicationInfo app_info = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app_info.apiVersion = VK_API_VERSION_1_3;
        VkInstanceCreateInfo instance_create_info = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        instance_create_info.pApplicationInfo = &app_info;

        VkInstance probe = VK_NULL_HANDLE;
        if (vkCreateInstance(&instance_create_info, nullptr, &probe) != VK_SUCCESS) {
            continue;
        }

        volkLoadInstanceOnly(probe);

        u32 device_count = 0;
        vkEnumeratePhysicalDevices(probe, &device_count, nullptr);
        TempArena         devices_scratch = TempBegin(scratch.arena);
        VkPhysicalDevice* devices = ArenaPushArray(scratch.arena, VkPhysicalDevice, device_count);
        vkEnumeratePhysicalDevices(probe, &device_count, devices);
        for (u32 j = 0; j < device_count; j++) {
            i32 score = ScorePhysicalDevice(devices[j], requirements);
            if (score > best_score) {
                best_score = score;
                best = manifests[i];
            }
        }

        TempEnd(devices_scratch);
        vkDestroyInstance(probe, nullptr);
    }

    SetVulkanDriverFilter({});
    best = StringCopy(arena, best);
    ScratchEnd(scratch);

    if (best.count > 0) {
        KINFO("[VulkanRendererBackend::Init]: Of %u Vulkan drivers, %S serves the preferred GPU", manifest_count, best);
    }

    return best;
}
#endif

bool VulkanRendererBackend::Init(ArenaAllocator* arena, RendererOptions* renderer_options) {
    // volk loads the Vulkan loader, which a machine without a Vulkan driver doesn't have
    VkResult result = volkInitialize();
    if (result != VK_SUCCESS) {
        KERROR("[VulkanRendererBackend::Init]: Vulkan isn't installed (volkInitialize returned %d)", result);
        return false;
    }

    g_context = VulkanContext{
        .options = renderer_options,
    };

    g_resource_manager = ResourceManager;

    g_context.allocation_callbacks = nullptr;
    g_context.framebuffer_width = Platform::GetWindow()->Width;
    g_context.framebuffer_height = Platform::GetWindow()->Height;

    // TODO: These requirements should come from a config or something
    VulkanPhysicalDeviceRequirements requirements = {};
    requirements.compute = true;
    requirements.graphics = true;
    requirements.present = true;
    requirements.transfer = true;
    requirements.depth_buffer = true;
    requirements.device_extensions_count = 2;
    // We add + 1 for VK_KHR_portability_subset
    const char* device_extensions[3];
    requirements.device_extensions = device_extensions;

    requirements.device_extensions[0] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    requirements.device_extensions[1] = VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME;
    requirements.gpu_preference = renderer_options->gpu_preference;

#if defined(KRAFT_PLATFORM_WINDOWS)
    if (requirements.gpu_preference == GPU_PREFERENCE_DISPLAY) {
        requirements.has_display_luid = FindDisplayAdapterLuid(requirements.display_luid);
        if (!requirements.has_display_luid) {
            KWARN("[VulkanRendererBackend::Init]: Couldn't tell which GPU the window's monitor is on, so a discrete GPU is preferred");
        }
    }

    // With a hint file, the loader loads only the preferred GPU's driver: the one remembered there, or else the one found now
    TempArena driver_scratch = ScratchBegin(&arena, 1);
    String8   driver_hint_path = renderer_options->gpu_driver_hint_path;
    String8   driver_manifest = {};
    bool      driver_discovered = false;
    if (driver_hint_path.count > 0) {
        driver_manifest = ReadVulkanDriverHint(driver_scratch.arena, driver_hint_path, requirements.gpu_preference);
        if (driver_manifest.count == 0) {
            driver_manifest = DiscoverVulkanDriverManifest(driver_scratch.arena, &requirements);
            driver_discovered = driver_manifest.count > 0;
        }

        SetVulkanDriverFilter(driver_manifest);
    }
#else
    String8 driver_manifest = {};
#endif

    // Each step logs why it fails, and VulkanSelectPhysicalDevice fails when no GPU can draw to the window
    // When only one driver was loaded, a failure gets a second attempt with every driver, and the hint is dropped
    bool device_selected = false;
    for (u32 attempt = 0; attempt < 2 && !device_selected; attempt++) {
        device_selected = CreateInstance() && CreateWindowSurface() && VulkanSelectPhysicalDevice(arena, &g_context, &requirements);
        if (!device_selected && attempt == 0 && driver_manifest.count > 0) {
            KWARN("[VulkanRendererBackend::Init]: Starting with only the driver %S failed, so every driver is looked at", driver_manifest);
            DestroyInstance();
#if defined(KRAFT_PLATFORM_WINDOWS)
            SetVulkanDriverFilter({});
            fs::RemoveFile(driver_hint_path);
            driver_discovered = false;
#endif
            driver_manifest = {};
        } else if (!device_selected) {
            break;
        }
    }

#if defined(KRAFT_PLATFORM_WINDOWS)
    if (device_selected && driver_discovered) {
        WriteVulkanDriverHint(driver_hint_path, driver_manifest, requirements.gpu_preference);
    }

    ScratchEnd(driver_scratch);
#endif

    if (!device_selected) {
        DestroyInstance();
        g_context = {};
        return false;
    }

    VulkanCreateLogicalDevice(arena, &g_context, &requirements);

    g_context.graphics_command_pool = g_resource_manager->CreateCommandPool({
        .DebugName = "PrimaryGfxCmdPool",
        .QueueFamilyIndex = (u32)g_context.physical_device.queue_family_info.graphics_queue_index,
        .Flags = COMMAND_POOL_CREATE_FLAGS_RESET_COMMAND_BUFFER_BIT,
    });

    KDEBUG("[VulkanRendererBackend::Init]: Graphics command pool created");

    //
    // Create all rendering resources
    //

    VulkanCreateSwapchain(&g_context, g_context.framebuffer_width, g_context.framebuffer_height, g_context.options->vsync);

    // After the swapchain exists, since its image format is chosen when it's created
    PhysicalDeviceFormatSpecs format_specs;
    {
        switch (g_context.physical_device.depth_buffer_format) {
        case VK_FORMAT_D16_UNORM:          format_specs.DepthBufferFormat = Format::D16_UNORM; break;
        case VK_FORMAT_D32_SFLOAT:         format_specs.DepthBufferFormat = Format::D32_SFLOAT; break;
        case VK_FORMAT_D16_UNORM_S8_UINT:  format_specs.DepthBufferFormat = Format::D16_UNORM_S8_UINT; break;
        case VK_FORMAT_D24_UNORM_S8_UINT:  format_specs.DepthBufferFormat = Format::D24_UNORM_S8_UINT; break;
        case VK_FORMAT_D32_SFLOAT_S8_UINT: format_specs.DepthBufferFormat = Format::D32_SFLOAT_S8_UINT; break;
        default:                           KFATAL("Unsupported depth buffer format %d", g_context.physical_device.depth_buffer_format);
        }
    }

    switch (g_context.swapchain.image_format.format) {
    case VK_FORMAT_R8G8B8A8_UNORM: format_specs.SwapchainFormat = Format::RGBA8_UNORM; break;
    case VK_FORMAT_R8G8B8_UNORM:   format_specs.SwapchainFormat = Format::RGB8_UNORM; break;
    case VK_FORMAT_B8G8R8A8_UNORM: format_specs.SwapchainFormat = Format::BGRA8_UNORM; break;
    case VK_FORMAT_B8G8R8_UNORM:   format_specs.SwapchainFormat = Format::BGR8_UNORM; break;
    default:                       KFATAL("Unsupported swapchain image format %d", g_context.swapchain.image_format.format);
    }

    g_resource_manager->SetPhysicalDeviceFormatSpecs(format_specs);

#if !KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    VulkanCreateRenderPass(
        &g_context, {0.10f, 0.10f, 0.10f, 1.0f}, {0.0f, 0.0f, (float)g_context.framebuffer_width, (float)g_context.framebuffer_height}, 1.0f, 0, &g_context.main_render_pass, true, "MainRenderPass"
    );
    CreateFramebuffers(&g_context.swapchain, &g_context.main_render_pass);
#endif
    CreateCommandBuffers();

    CreateArray(g_context.image_available_semaphores, g_context.swapchain.image_count);
    CreateArray(g_context.render_complete_semaphores, g_context.swapchain.image_count);
    CreateArray(g_context.in_flight_image_to_fence_map, g_context.swapchain.image_count);
    CreateArray(g_context.wait_fences, g_context.swapchain.image_count);

    for (u32 i = 0; i < g_context.swapchain.image_count; ++i) {
        VkSemaphoreCreateInfo create_info = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        vkCreateSemaphore(g_context.logical_device.handle, &create_info, g_context.allocation_callbacks, &g_context.image_available_semaphores[i]);
        vkCreateSemaphore(g_context.logical_device.handle, &create_info, g_context.allocation_callbacks, &g_context.render_complete_semaphores[i]);

        VulkanCreateFence(&g_context, true, &g_context.wait_fences[i]);
        g_context.in_flight_image_to_fence_map[i] = &g_context.wait_fences[i];
    }

    g_context.default_texture_sampler = ResourceManager->CreateTextureSampler({});
    KASSERT(g_context.default_texture_sampler.IsInvalid() == false);

    // Global Descriptor Sets
    {
        // First, we create our descriptor pool
        const u32            global_pool_size = 128 * g_context.swapchain.image_count;
        VkDescriptorPoolSize pool_sizes[] = {
            {VK_DESCRIPTOR_TYPE_SAMPLER, global_pool_size},
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, global_pool_size},
            {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, global_pool_size},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, global_pool_size},
            {VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, global_pool_size},
            {VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, global_pool_size},
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, global_pool_size},
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, global_pool_size},
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, global_pool_size},
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, global_pool_size},
            {VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, global_pool_size},
        };

        VkDescriptorPoolCreateInfo descriptor_pool_create_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        descriptor_pool_create_info.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
        descriptor_pool_create_info.poolSizeCount = sizeof(pool_sizes) / sizeof(pool_sizes[0]);
        descriptor_pool_create_info.pPoolSizes = &pool_sizes[0];
        descriptor_pool_create_info.maxSets = global_pool_size * sizeof(pool_sizes) / sizeof(pool_sizes[0]);

        vkCreateDescriptorPool(g_context.logical_device.handle, &descriptor_pool_create_info, g_context.allocation_callbacks, &g_context.global_descriptor_pool);

        // Descriptor sets
        VkDescriptorSetLayoutBinding global_data_layout_bindings[3] = {};

        // Binding #0: Global Shader Data - Projection, View, Camera, etc
        global_data_layout_bindings[0].binding = 0;
        global_data_layout_bindings[0].descriptorCount = 1;
        global_data_layout_bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        global_data_layout_bindings[0].pImmutableSamplers = 0;
        global_data_layout_bindings[0].stageFlags = VK_SHADER_STAGE_ALL;

        u32 max_sampler_count = KRAFT_VULKAN_MAX_SAMPLERS_ALLOWED;
        if (g_context.physical_device.properties.limits.maxSamplerAllocationCount < KRAFT_VULKAN_MAX_SAMPLERS_ALLOWED) {
            max_sampler_count = g_context.physical_device.properties.limits.maxSamplerAllocationCount;
            KWARN(
                "Renderer::Init: The device does not support the expected sampler allocation limit of %d (Only %d sampler allocations are supported)",
                KRAFT_VULKAN_MAX_SAMPLERS_ALLOWED,
                max_sampler_count
            );
        }

        // Binding #1: Default texture Sampler
        global_data_layout_bindings[1].binding = 1;
        global_data_layout_bindings[1].descriptorCount = max_sampler_count;
        global_data_layout_bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
        global_data_layout_bindings[1].pImmutableSamplers = 0;
        global_data_layout_bindings[1].stageFlags = VK_SHADER_STAGE_ALL;

        // Binding #2: Global materials array
        global_data_layout_bindings[2].binding = 2;
        global_data_layout_bindings[2].descriptorCount = 1;
        global_data_layout_bindings[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        global_data_layout_bindings[2].pImmutableSamplers = 0;
        global_data_layout_bindings[2].stageFlags = VK_SHADER_STAGE_ALL;

        VkDescriptorSetLayoutCreateInfo global_data_layout_create_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        global_data_layout_create_info.bindingCount = KRAFT_C_ARRAY_SIZE(global_data_layout_bindings);
        global_data_layout_create_info.pBindings = &global_data_layout_bindings[0];
        global_data_layout_create_info.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;

        KRAFT_VK_CHECK(vkCreateDescriptorSetLayout(
            g_context.logical_device.handle, &global_data_layout_create_info, g_context.allocation_callbacks, &g_context.descriptor_set_layouts[g_context.descriptor_set_layouts_count++]
        ));

        // Set 1: This Set is unused
        VkDescriptorSetLayoutBinding unused_set_layout_binding = {};
        unused_set_layout_binding.binding = 0;
        unused_set_layout_binding.descriptorCount = 1;
        unused_set_layout_binding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        unused_set_layout_binding.pImmutableSamplers = 0;
        unused_set_layout_binding.stageFlags = VK_SHADER_STAGE_ALL;

        VkDescriptorSetLayoutCreateInfo unused_set_layout_create_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        unused_set_layout_create_info.bindingCount = 1;
        unused_set_layout_create_info.pBindings = &unused_set_layout_binding;

        KRAFT_VK_CHECK(vkCreateDescriptorSetLayout(
            g_context.logical_device.handle, &unused_set_layout_create_info, g_context.allocation_callbacks, &g_context.descriptor_set_layouts[g_context.descriptor_set_layouts_count++]
        ));

        // Set 2: Textures
        // Binding #0: Global texture array
        VkDescriptorSetLayoutBinding texture_data_layout_binding = {};
        texture_data_layout_binding.binding = 0;
        texture_data_layout_binding.descriptorCount = KRAFT_RENDERER__MAX_GLOBAL_TEXTURES; // Number of global textures
        texture_data_layout_binding.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        texture_data_layout_binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        texture_data_layout_binding.pImmutableSamplers = 0;

        VkDescriptorBindingFlags binding_flags = VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT | VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT;
        VkDescriptorSetLayoutBindingFlagsCreateInfo set_binding_flags = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO};
        set_binding_flags.bindingCount = 1;
        set_binding_flags.pBindingFlags = &binding_flags;

        VkDescriptorSetLayoutCreateInfo texture_set_layout_create_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        texture_set_layout_create_info.bindingCount = 1;
        texture_set_layout_create_info.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
        texture_set_layout_create_info.pBindings = &texture_data_layout_binding;
        texture_set_layout_create_info.pNext = &set_binding_flags;

        KRAFT_VK_CHECK(vkCreateDescriptorSetLayout(
            g_context.logical_device.handle, &texture_set_layout_create_info, g_context.allocation_callbacks, &g_context.descriptor_set_layouts[g_context.descriptor_set_layouts_count++]
        ));

        u32                                                texture_count = KRAFT_RENDERER__MAX_GLOBAL_TEXTURES;
        VkDescriptorSetVariableDescriptorCountAllocateInfo set_allocate_count_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_ALLOCATE_INFO};
        set_allocate_count_info.descriptorSetCount = 1;
        set_allocate_count_info.pDescriptorCounts = &texture_count;

        VkDescriptorSetAllocateInfo set_allocate_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        set_allocate_info.pNext = &set_allocate_count_info;
        set_allocate_info.descriptorPool = g_context.global_descriptor_pool;
        set_allocate_info.descriptorSetCount = 1;
        set_allocate_info.pSetLayouts = &g_context.descriptor_set_layouts[2];

        KRAFT_VK_CHECK(vkAllocateDescriptorSets(g_context.logical_device.handle, &set_allocate_info, &g_context.global_textures_descriptor_set));
    }

    // Create vertex and index buffers
    if (!CreateBuffers()) {
        KFATAL("[VulkanRendererBackend::Init]: Failed to create buffers");
        return false;
    }

    KSUCCESS("[VulkanRendererBackend::Init]: Backend init success!");

    return true;
}

bool VulkanRendererBackend::Shutdown() {
    vkDeviceWaitIdle(g_context.logical_device.handle);
    g_resource_manager->Clear();

    vkDestroyDescriptorPool(g_context.logical_device.handle, g_context.global_descriptor_pool, g_context.allocation_callbacks);

    for (u32 i = 0; i < g_context.descriptor_set_layouts_count; i++) {
        vkDestroyDescriptorSetLayout(g_context.logical_device.handle, g_context.descriptor_set_layouts[i], g_context.allocation_callbacks);
    }

    for (u32 i = 0; i < g_context.swapchain.image_count; ++i) {
        vkDestroySemaphore(g_context.logical_device.handle, g_context.image_available_semaphores[i], g_context.allocation_callbacks);
        g_context.image_available_semaphores[i] = 0;

        vkDestroySemaphore(g_context.logical_device.handle, g_context.render_complete_semaphores[i], g_context.allocation_callbacks);
        g_context.render_complete_semaphores[i] = 0;

        VulkanDestroyFence(&g_context, &g_context.wait_fences[i]);
    }

    DestroyArray(g_context.image_available_semaphores);
    DestroyArray(g_context.render_complete_semaphores);
    DestroyArray(g_context.wait_fences);

    // Destroy command buffers
    // Destroyed when the resource manager is destroyed
    // DestroyCommandBuffers();
#if KRAFT_ENABLE_VK_DYNAMIC_RENDERING

#else
    // Destroy framebuffers
    DestroyFramebuffers(&g_context.swapchain);
    VulkanDestroyRenderPass(&g_context, &g_context.main_render_pass);
#endif

    VulkanDestroySwapchain(&g_context);
    VulkanDestroyLogicalDevice(&g_context);
    DestroyInstance();

    // g_resource_manager->Destroy();

    return true;
}

i32 VulkanRendererBackend::PrepareFrame() {
    VulkanFence* fence = g_context.in_flight_image_to_fence_map[g_context.swapchain.current_frame];
    if (!VulkanWaitForFence(&g_context, fence, UINT64_MAX)) {
        KERROR("[VulkanRendererBackend::PrepareFrame]: VulkanWaitForFence failed");
        return -1;
    }

    VulkanResetFence(&g_context, fence);

    // Acquire the next image
    if (!VulkanAcquireNextImageIndex(&g_context, UINT64_MAX, g_context.image_available_semaphores[g_context.swapchain.current_frame], 0, &g_context.current_swapchain_image_index)) {
        return -1;
    }

    // Record commands
    // g_context.active_command_buffer = g_context.graphics_command_buffers[g_context.current_swapchain_image_index];

    // VulkanCommandBuffer* gpu_cmd_buffer = g_resource_manager->GetCommandBufferPool().Get(g_context.active_command_buffer);
    // VulkanResetCommandBuffer(gpu_cmd_buffer);
    // VulkanBeginCommandBuffer(gpu_cmd_buffer, false, false, false);

    // return g_context.swapchain.current_frame;
    return g_context.current_swapchain_image_index;
}

bool VulkanRendererBackend::BeginFrame() {
    // Record commands
    g_context.active_command_buffer = g_context.graphics_command_buffers[g_context.current_swapchain_image_index];

    VulkanCommandBuffer* gpu_cmd_buffer = VulkanResourceManagerApi::GetCommandBuffer(g_context.active_command_buffer);
    VulkanResetCommandBuffer(gpu_cmd_buffer);
    VulkanBeginCommandBuffer(gpu_cmd_buffer, false, false, false);

#if KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    bool msaa_enabled = g_context.swapchain.msaa_sample_count != VK_SAMPLE_COUNT_1_BIT;

    // We must manually transition the swapchain image to the right format for dynamic rendering
    // Depth target
    ImageBarrier(
        VulkanResourceManagerApi::GetTexture(g_context.swapchain.depth_attachment)->image,
        VK_DEPENDENCY_BY_REGION_BIT,
        {
            .src_stage_mask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            .dst_stage_mask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
            .src_access_mask = 0,
            .dst_access_mask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            .old_layout = VK_IMAGE_LAYOUT_UNDEFINED,
            .new_layout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
            .aspect_mask = VK_IMAGE_ASPECT_DEPTH_BIT,
            .base_mip_level = 0,
            .level_count = VK_REMAINING_MIP_LEVELS,
        }
    );

    // Swapchain color target (resolve target when MSAA, render target otherwise)
    ImageBarrier(
        g_context.swapchain.images[g_context.current_swapchain_image_index],
        VK_DEPENDENCY_BY_REGION_BIT,
        {
            .src_stage_mask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            .dst_stage_mask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            .src_access_mask = 0,
            .dst_access_mask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .old_layout = VK_IMAGE_LAYOUT_UNDEFINED,
            .new_layout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
            .aspect_mask = VK_IMAGE_ASPECT_COLOR_BIT,
            .base_mip_level = 0,
            .level_count = VK_REMAINING_MIP_LEVELS,
        }
    );

    // MSAA color target barrier
    if (msaa_enabled) {
        ImageBarrier(
            VulkanResourceManagerApi::GetTexture(g_context.swapchain.msaa_color_attachment)->image,
            VK_DEPENDENCY_BY_REGION_BIT,
            {
                .src_stage_mask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                .dst_stage_mask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                .src_access_mask = 0,
                .dst_access_mask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                .old_layout = VK_IMAGE_LAYOUT_UNDEFINED,
                .new_layout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
                .aspect_mask = VK_IMAGE_ASPECT_COLOR_BIT,
                .base_mip_level = 0,
                .level_count = VK_REMAINING_MIP_LEVELS,
            }
        );
    }

    VkRenderingAttachmentInfo color_attachment_info = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    if (msaa_enabled) {
        // Render to MSAA image, resolve to swapchain
        color_attachment_info.imageView = VulkanResourceManagerApi::GetTexture(g_context.swapchain.msaa_color_attachment)->view;
        color_attachment_info.imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
        color_attachment_info.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color_attachment_info.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE; // MSAA image doesn't need to be stored
        color_attachment_info.clearValue.color = {{0x1a / 255.0f, 0x1a / 255.0f, 0x1a / 255.0f, 1.0f}};
        color_attachment_info.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
        color_attachment_info.resolveImageView = g_context.swapchain.image_views[g_context.current_swapchain_image_index];
        color_attachment_info.resolveImageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
    } else {
        color_attachment_info.imageView = g_context.swapchain.image_views[g_context.current_swapchain_image_index];
        color_attachment_info.imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
        color_attachment_info.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color_attachment_info.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color_attachment_info.clearValue.color = {{0x1a / 255.0f, 0x1a / 255.0f, 0x1a / 255.0f, 1.0f}};
    }

    VkRenderingAttachmentInfo depth_attachment_info = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth_attachment_info.imageView = VulkanResourceManagerApi::GetTexture(g_context.swapchain.depth_attachment)->view;
    depth_attachment_info.imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
    depth_attachment_info.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth_attachment_info.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth_attachment_info.clearValue.depthStencil = {1.f, 0};

    VkRenderingInfo rendering_info = {VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering_info.renderArea.extent.width = g_context.framebuffer_width;
    rendering_info.renderArea.extent.height = g_context.framebuffer_height;
    rendering_info.layerCount = 1;
    rendering_info.colorAttachmentCount = 1;
    rendering_info.pColorAttachments = &color_attachment_info;
    rendering_info.pDepthAttachment = &depth_attachment_info;

    vkCmdBeginRendering(gpu_cmd_buffer->resource, &rendering_info);
#else
    VulkanBeginRenderPass(gpu_cmd_buffer, &g_context.main_render_pass, g_context.swapchain.framebuffers[g_context.current_swapchain_image_index].handle, VK_SUBPASS_CONTENTS_INLINE);

    g_context.main_render_pass.rect.z = (f32)g_context.framebuffer_width;
    g_context.main_render_pass.rect.w = (f32)g_context.framebuffer_height;
#endif

    g_backend_state.buffers_to_submit[g_backend_state.buffers_to_submit_num] = gpu_cmd_buffer->resource;
    g_backend_state.buffers_to_submit_num++;

    VkViewport viewport = {};
    viewport.x = 0;
    viewport.y = (f32)g_context.framebuffer_height;
    viewport.width = (f32)g_context.framebuffer_width;
    viewport.height = -(f32)g_context.framebuffer_height;
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;

    vkCmdSetViewport(gpu_cmd_buffer->resource, 0, 1, &viewport);

    VkRect2D scissor = {};
    scissor.extent = {g_context.framebuffer_width, g_context.framebuffer_height};

    vkCmdSetScissor(gpu_cmd_buffer->resource, 0, 1, &scissor);
    vkCmdSetCullMode(gpu_cmd_buffer->resource, VK_CULL_MODE_NONE);
    // vkCmdSetDepthBias(gpu_cmd_buffer->Resource, 16, 0, 1);

    return true;
}

// Records a copy of the current swapchain image, which must be in VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, into `buffer`
// The image goes back to that layout after, and the copy is made visible to the host
static void RecordFrameCapture(VulkanCommandBuffer* cmd_buffer, VkBuffer buffer) {
    VkImage image = g_context.swapchain.images[g_context.current_swapchain_image_index];
    ImageBarrier(
        image,
        0,
        {
            .src_stage_mask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            .dst_stage_mask = VK_PIPELINE_STAGE_2_COPY_BIT,
            .src_access_mask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            .dst_access_mask = VK_ACCESS_2_TRANSFER_READ_BIT,
            .old_layout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            .new_layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .aspect_mask = VK_IMAGE_ASPECT_COLOR_BIT,
            .base_mip_level = 0,
            .level_count = VK_REMAINING_MIP_LEVELS,
        }
    );

    VkBufferImageCopy region = {};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {g_context.framebuffer_width, g_context.framebuffer_height, 1};
    vkCmdCopyImageToBuffer(cmd_buffer->resource, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &region);

    ImageBarrier(
        image,
        0,
        {
            .src_stage_mask = VK_PIPELINE_STAGE_2_COPY_BIT,
            .dst_stage_mask = VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
            .src_access_mask = VK_ACCESS_2_TRANSFER_READ_BIT,
            .dst_access_mask = 0,
            .old_layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .new_layout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            .aspect_mask = VK_IMAGE_ASPECT_COLOR_BIT,
            .base_mip_level = 0,
            .level_count = VK_REMAINING_MIP_LEVELS,
        }
    );

    VkMemoryBarrier2 to_host = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    to_host.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    to_host.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    to_host.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    to_host.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    VkDependencyInfo dependency_info = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency_info.memoryBarrierCount = 1;
    dependency_info.pMemoryBarriers = &to_host;
    vkCmdPipelineBarrier2(cmd_buffer->resource, &dependency_info);
}

// Copies a frame read back by RecordFrameCapture into `capture`, as RGBA with alpha 255
static void CopyFrameCapture(const u8* rows, u32 width, u32 height, FrameCapture* capture) {
    VkFormat format = g_context.swapchain.image_format.format;
    bool     bgra = format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB;
    u32      red = bgra ? 2 : 0;
    u32      blue = bgra ? 0 : 2;

    capture->pixels = (u8*)Malloc((u64)width * height * 4, MEMORY_TAG_RENDERER);
    capture->width = width;
    capture->height = height;
    for (u64 i = 0; i < (u64)width * height; i++) {
        capture->pixels[i * 4 + 0] = rows[i * 4 + red];
        capture->pixels[i * 4 + 1] = rows[i * 4 + 1];
        capture->pixels[i * 4 + 2] = rows[i * 4 + blue];
        capture->pixels[i * 4 + 3] = 255;
    }
}

bool VulkanRendererBackend::EndFrame(FrameCapture* capture) {
    VulkanCommandBuffer* gpu_cmd_buffer = VulkanResourceManagerApi::GetCommandBuffer(g_context.active_command_buffer);

#if KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    vkCmdEndRendering(gpu_cmd_buffer->resource);

    // Transition the image to be present-able
    ImageBarrier(
        g_context.swapchain.images[g_context.current_swapchain_image_index],
        VK_DEPENDENCY_BY_REGION_BIT,
        {
            .src_stage_mask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            .dst_stage_mask = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
            .src_access_mask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .dst_access_mask = 0,
            .old_layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .new_layout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            .aspect_mask = VK_IMAGE_ASPECT_COLOR_BIT,
            .base_mip_level = 0,
            .level_count = VK_REMAINING_MIP_LEVELS,
        }
    );
#else
    VulkanEndRenderPass(gpu_cmd_buffer, &g_context.main_render_pass);
#endif

    // Both ways of rendering leave the swapchain image in VK_IMAGE_LAYOUT_PRESENT_SRC_KHR here
    Handle<Buffer> capture_buffer = Handle<Buffer>::Invalid();
    u32            capture_width = g_context.framebuffer_width;
    u32            capture_height = g_context.framebuffer_height;
    if (capture && !g_context.swapchain.capturable) {
        KWARN("The frame can't be captured; set RendererOptions::allow_frame_capture");
    } else if (capture) {
        capture_buffer = g_resource_manager->CreateBuffer({
            .DebugName = "FrameCapture",
            .Size = (u64)capture_width * capture_height * 4,
            .UsageFlags = BUFFER_USAGE_FLAGS_TRANSFER_DST,
            .MemoryPropertyFlags = MEMORY_PROPERTY_FLAGS_HOST_VISIBLE | MEMORY_PROPERTY_FLAGS_HOST_COHERENT,
            .MapMemory = true,
        });

        RecordFrameCapture(gpu_cmd_buffer, VulkanResourceManagerApi::GetBuffer(capture_buffer)->handle);
    }

    VulkanEndCommandBuffer(gpu_cmd_buffer);

    VkPipelineStageFlags wait_stage_mask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo         submit_info = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit_info.commandBufferCount = g_backend_state.buffers_to_submit_num;
    submit_info.pCommandBuffers = &g_backend_state.buffers_to_submit[0];
    submit_info.waitSemaphoreCount = 1;
    submit_info.pWaitSemaphores = &g_context.image_available_semaphores[g_context.swapchain.current_frame];
    submit_info.signalSemaphoreCount = 1;
    submit_info.pSignalSemaphores = &g_context.render_complete_semaphores[g_context.current_swapchain_image_index];
    submit_info.pWaitDstStageMask = &wait_stage_mask;

    VulkanFence* frame_fence = g_context.in_flight_image_to_fence_map[g_context.swapchain.current_frame];
    KRAFT_VK_CHECK(vkQueueSubmit(g_context.logical_device.graphics_queue, 1, &submit_info, frame_fence->handle));

    VulkanSetCommandBufferSubmitted(gpu_cmd_buffer);

    // Present the swapchain!
    VkPresentInfoKHR present_info = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    present_info.waitSemaphoreCount = 1;
    present_info.pWaitSemaphores = &g_context.render_complete_semaphores[g_context.current_swapchain_image_index];
    present_info.swapchainCount = 1;
    present_info.pSwapchains = &g_context.swapchain.resource;
    present_info.pImageIndices = &g_context.current_swapchain_image_index;
    present_info.pResults = 0;

    VkResult result = vkQueuePresentKHR(g_context.logical_device.present_queue, &present_info);
    // Common case
    if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) {
        g_context.swapchain.current_frame = (g_context.swapchain.current_frame + 1) % g_context.swapchain.max_frames_in_flight;
    } else if (result == VK_ERROR_OUT_OF_DATE_KHR) {
        VulkanRecreateSwapchain(&g_context);
    } else {
        KERROR("[VulkanPresentSwapchain]: Presentation failed!");
    }

    if (!capture_buffer.IsInvalid()) {
        // PrepareFrame resets the fence later; waiting doesn't
        if (VulkanWaitForFence(&g_context, frame_fence, UINT64_MAX)) {
            CopyFrameCapture(g_resource_manager->GetBufferData(capture_buffer), capture_width, capture_height, capture);
        } else {
            KERROR("[VulkanRendererBackend::EndFrame]: Waiting for the captured frame failed");
        }

        g_resource_manager->DestroyBuffer(capture_buffer);
    }

    g_backend_state.buffers_to_submit_num = 0;

    return true;
}

void VulkanRendererBackend::OnResize(int width, int height) {
    vkDeviceWaitIdle(g_context.logical_device.handle);

    if (width == 0 || height == 0) {
        KERROR("Cannot recreate swapchain because width/height is 0 | %d, %d", width, height);
        return;
    }

    g_context.framebuffer_width = width;
    g_context.framebuffer_height = height;

    VulkanRecreateSwapchain(&g_context);

    DestroyCommandBuffers();
    CreateCommandBuffers();

#if KRAFT_ENABLE_VK_DYNAMIC_RENDERING

#else
    g_context.main_render_pass.rect = {0.0f, 0.0f, (float)g_context.framebuffer_width, (float)g_context.framebuffer_height};
    CreateFramebuffers(&g_context.swapchain, &g_context.main_render_pass);
#endif
}

void VulkanRendererBackend::CreateRenderPipeline(Shader* shader) {
    TempArena                     scratch = ScratchBegin(0, 0);
    const shaderfx::ShaderEffect& effect = shader->ShaderEffect;

    // === SHARED: Descriptor set layouts and pipeline layout (same for all variants) ===

    VkDescriptorSetLayout descriptor_set_layouts[KRAFT_VULKAN_MAX_DESCRIPTOR_SETS_PER_SHADER] = {0};
    u32                   layouts_count = 0;
    while (layouts_count < g_context.descriptor_set_layouts_count) {
        descriptor_set_layouts[layouts_count++] = g_context.descriptor_set_layouts[layouts_count];
    }

    KASSERT(layouts_count <= KRAFT_VULKAN_NUM_INBUILT_DESCRIPTOR_SETS);

    VulkanShader* internal_shader_data = (VulkanShader*)Malloc(sizeof(VulkanShader), MEMORY_TAG_RENDERER, true);

    // Collect bindings into sets
    shaderfx::ResourceBinding bindings_by_set[KRAFT_VULKAN_MAX_DESCRIPTOR_SETS_PER_SHADER][KRAFT_VULKAN_MAX_BINDINGS_PER_SET] = {};
    u32                       max_set_number = 0;
    for (u32 i = 0; i < effect.global_resource_count; i++) {
        for (u32 j = 0; j < effect.global_resources[i].binding_count; j++) {
            const shaderfx::ResourceBinding& binding = effect.global_resources[i].bindings[j];
            bindings_by_set[binding.set][binding.binding] = binding;

            max_set_number = binding.set > max_set_number ? binding.set : max_set_number;
        }
    }

    for (u32 i = 0; i < effect.local_resource_count; i++) {
        for (u32 j = 0; j < effect.local_resources[i].binding_count; j++) {
            const shaderfx::ResourceBinding& binding = effect.local_resources[i].bindings[j];
            bindings_by_set[binding.set][binding.binding] = binding;

            max_set_number = binding.set > max_set_number ? binding.set : max_set_number;
        }
    }

    KASSERT(max_set_number < KRAFT_VULKAN_MAX_DESCRIPTOR_SETS_PER_SHADER);

    for (u32 set = KRAFT_VULKAN_NUM_INBUILT_DESCRIPTOR_SETS; set <= max_set_number; set++) {
        VkDescriptorSetLayoutBinding* bindings = ArenaPushArray(scratch.arena, VkDescriptorSetLayoutBinding, KRAFT_VULKAN_MAX_BINDINGS);
        u32                           binding_count = 0;
        for (u32 binding_idx = 0; binding_idx < 16; binding_idx++) {
            const shaderfx::ResourceBinding& binding = bindings_by_set[set][binding_idx];
            if (binding.set == set) {
                VkDescriptorSetLayoutBinding* binding_ref = &bindings[binding_count];
                binding_ref->binding = binding.binding;
                binding_ref->descriptorCount = 1;
                binding_ref->descriptorType = ToVulkanResourceType(binding.type);
                binding_ref->pImmutableSamplers = 0;
                binding_ref->stageFlags = ToVulkanShaderStageFlags(binding.stage);
                binding_count++;
            }
        }

        VkDescriptorSetLayoutCreateInfo descriptor_create_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        descriptor_create_info.bindingCount = binding_count;
        descriptor_create_info.pBindings = &bindings[0];

        KRAFT_VK_CHECK(vkCreateDescriptorSetLayout(
            g_context.logical_device.handle, &descriptor_create_info, g_context.allocation_callbacks, &internal_shader_data->descriptor_set_layouts[set - (KRAFT_VULKAN_NUM_CUSTOM_DESCRIPTOR_SETS - 1)]
        ));

        VkDescriptorSetAllocateInfo set_allocate_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        set_allocate_info.descriptorPool = g_context.global_descriptor_pool;
        set_allocate_info.descriptorSetCount = 1;
        set_allocate_info.pSetLayouts = &internal_shader_data->descriptor_set_layouts[set - (KRAFT_VULKAN_NUM_CUSTOM_DESCRIPTOR_SETS - 1)];

        vkAllocateDescriptorSets(g_context.logical_device.handle, &set_allocate_info, &internal_shader_data->descriptor_sets[set - (KRAFT_VULKAN_NUM_CUSTOM_DESCRIPTOR_SETS - 1)]);

        descriptor_set_layouts[set] = internal_shader_data->descriptor_set_layouts[set - (KRAFT_VULKAN_NUM_CUSTOM_DESCRIPTOR_SETS - 1)];
        layouts_count = set + 1;
    }

    VkPipelineLayoutCreateInfo layout_create_info = {};
    layout_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layout_create_info.setLayoutCount = layouts_count;
    layout_create_info.pSetLayouts = &descriptor_set_layouts[0];
    layout_create_info.pushConstantRangeCount = 1;
    VkPushConstantRange push_constant_range = {
        .stageFlags = VK_SHADER_STAGE_ALL,
        .offset = 0,
        .size = 128,
    };
    layout_create_info.pPushConstantRanges = &push_constant_range;

    VkPipelineLayout pipeline_layout;
    KRAFT_VK_CHECK(vkCreatePipelineLayout(g_context.logical_device.handle, &layout_create_info, g_context.allocation_callbacks, &pipeline_layout));
    KASSERT(pipeline_layout);

    String8 shader_effect_name = effect.name;
    String8 debug_pipeline_layout_name = StringCat(scratch.arena, shader_effect_name, String8Raw("PipelineLayout"));

    KRAFT_RENDERER_SET_OBJECT_NAME(pipeline_layout, VK_OBJECT_TYPE_PIPELINE_LAYOUT, debug_pipeline_layout_name.str);

    internal_shader_data->pipeline_layout = pipeline_layout;
    internal_shader_data->pipeline_count = effect.variant_count;
    internal_shader_data->pipelines = (VkPipeline*)Malloc(sizeof(VkPipeline) * effect.variant_count, MEMORY_TAG_RENDERER, true);

    // Create a pipeline for every shader variant specified
    for (u32 v = 0; v < effect.variant_count; v++) {
        const shaderfx::VariantDefinition& variant = effect.variants[v];
        VkGraphicsPipelineCreateInfo       pipeline_create_info = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};

        // Shader stages
        u32                              shader_stage_count = variant.shader_stage_count;
        VkPipelineShaderStageCreateInfo* pipeline_shader_stage_create_infos = ArenaPushArray(scratch.arena, VkPipelineShaderStageCreateInfo, shader_stage_count);
        VkShaderModule*                  shader_modules = ArenaPushArray(scratch.arena, VkShaderModule, shader_stage_count);

        for (int j = 0; j < shader_stage_count; j++) {
            const shaderfx::VariantDefinition::ShaderDefinition& shader_def = variant.shader_stages[j];

            VkShaderModuleCreateInfo info = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            info.codeSize = shader_def.code_fragment.code.count;
            info.pCode = (u32*)shader_def.code_fragment.code.ptr;

            VkShaderModule shader_module;
            KRAFT_VK_CHECK(vkCreateShaderModule(g_context.logical_device.handle, &info, g_context.allocation_callbacks, &shader_module));
            KASSERT(shader_module);

            VkPipelineShaderStageCreateInfo shader_stage_info = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
            shader_stage_info.module = shader_module;
            shader_stage_info.pName = "main";
            shader_stage_info.stage = ToVulkanShaderStageFlagBits(shader_def.stage);

            pipeline_shader_stage_create_infos[j] = shader_stage_info;
            shader_modules[j] = shader_module;
        }

        // Input bindings and attributes
        // u64                              input_binding_count = variant.vertex_layout->input_binding_count;
        // VkVertexInputBindingDescription* input_binding_descs = ArenaPushArray(scratch.arena, VkVertexInputBindingDescription, input_binding_count);
        // for (int j = 0; j < input_binding_count; j++)
        // {
        //     const shaderfx::VertexInputBinding& input_binding_def = variant.vertex_layout->input_bindings[j];
        //     input_binding_descs[j].binding = input_binding_def.binding;
        //     input_binding_descs[j].inputRate = input_binding_def.input_rate == VertexInputRate::PerVertex ? VK_VERTEX_INPUT_RATE_VERTEX : VK_VERTEX_INPUT_RATE_INSTANCE;
        //     input_binding_descs[j].stride = input_binding_def.stride;
        // }

        // u64                                attribute_count = variant.vertex_layout->attribute_count;
        // VkVertexInputAttributeDescription* attribute_descs = ArenaPushArray(scratch.arena, VkVertexInputAttributeDescription, attribute_count);
        // for (int j = 0; j < attribute_count; j++)
        // {
        //     const shaderfx::VertexAttribute& vertex_attribute_def = variant.vertex_layout->attributes[j];
        //     attribute_descs[j].location = vertex_attribute_def.location;
        //     attribute_descs[j].format = ToVulkanFormat(vertex_attribute_def.format);
        //     attribute_descs[j].binding = vertex_attribute_def.binding;
        //     attribute_descs[j].offset = vertex_attribute_def.offset;
        // }

        // "Hello world"
        // [  ]

        VkPipelineViewportStateCreateInfo viewport_state_create_info = {};
        viewport_state_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        viewport_state_create_info.viewportCount = 1;
        viewport_state_create_info.scissorCount = 1;
        pipeline_create_info.pViewportState = &viewport_state_create_info;

        VkPipelineRasterizationStateCreateInfo raster_state_create_info = {};
        raster_state_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        raster_state_create_info.depthClampEnable = VK_FALSE;
        raster_state_create_info.rasterizerDiscardEnable = VK_FALSE;
        raster_state_create_info.polygonMode = ToVulkanPolygonMode(variant.render_state->polygon_mode);
        raster_state_create_info.lineWidth = g_context.physical_device.features.wideLines ? variant.render_state->line_width : 1.0f;
        raster_state_create_info.cullMode = ToVulkanCullModeFlagBits(variant.render_state->cull_mode);
        raster_state_create_info.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        raster_state_create_info.depthBiasEnable = VK_FALSE;
        raster_state_create_info.depthBiasConstantFactor = 0.0f;
        raster_state_create_info.depthBiasClamp = 0.0f;
        raster_state_create_info.depthBiasSlopeFactor = 0.0f;
        pipeline_create_info.pRasterizationState = &raster_state_create_info;

        VkPipelineMultisampleStateCreateInfo multisample_state_create_info = {};
        multisample_state_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        multisample_state_create_info.sampleShadingEnable = VK_FALSE;
        multisample_state_create_info.rasterizationSamples = variant.msaa_samples > 0 ? (VkSampleCountFlagBits)variant.msaa_samples : g_context.swapchain.msaa_sample_count;
        multisample_state_create_info.minSampleShading = 1.0f;
        multisample_state_create_info.pSampleMask = 0;
        multisample_state_create_info.alphaToCoverageEnable = VK_FALSE;
        multisample_state_create_info.alphaToOneEnable = VK_FALSE;
        pipeline_create_info.pMultisampleState = &multisample_state_create_info;

        VkPipelineDepthStencilStateCreateInfo depth_stencil_state_create_info = {};
        depth_stencil_state_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        depth_stencil_state_create_info.depthTestEnable = variant.render_state->z_test_op > CompareOp::Never ? VK_TRUE : VK_FALSE;
        depth_stencil_state_create_info.depthWriteEnable = variant.render_state->z_write_enable;
        depth_stencil_state_create_info.depthCompareOp = ToVulkanCompareOp(variant.render_state->z_test_op);
        depth_stencil_state_create_info.depthBoundsTestEnable = VK_FALSE;
        depth_stencil_state_create_info.stencilTestEnable = VK_FALSE;
        pipeline_create_info.pDepthStencilState = &depth_stencil_state_create_info;

        VkPipelineColorBlendAttachmentState color_blend_attachment_state = {};
        VkPipelineColorBlendStateCreateInfo color_blend_state_create_info = {};
        color_blend_state_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        color_blend_state_create_info.logicOpEnable = VK_FALSE;
        color_blend_state_create_info.logicOp = VK_LOGIC_OP_COPY;

        if (variant.has_color_output) {
            color_blend_attachment_state.blendEnable = variant.render_state->blend_enable;
            if (variant.render_state->blend_enable) {
                color_blend_attachment_state.srcColorBlendFactor = ToVulkanBlendFactor(variant.render_state->blend_mode.src_color_blend_factor);
                color_blend_attachment_state.dstColorBlendFactor = ToVulkanBlendFactor(variant.render_state->blend_mode.dst_color_blend_factor);
                color_blend_attachment_state.colorBlendOp = ToVulkanBlendOp(variant.render_state->blend_mode.color_blend_op);
                color_blend_attachment_state.srcAlphaBlendFactor = ToVulkanBlendFactor(variant.render_state->blend_mode.src_alpha_blend_factor);
                color_blend_attachment_state.dstAlphaBlendFactor = ToVulkanBlendFactor(variant.render_state->blend_mode.dst_alpha_blend_factor);
                color_blend_attachment_state.alphaBlendOp = ToVulkanBlendOp(variant.render_state->blend_mode.alpha_blend_op);
            }
            color_blend_attachment_state.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
            color_blend_state_create_info.attachmentCount = 1;
            color_blend_state_create_info.pAttachments = &color_blend_attachment_state;
        } else {
            color_blend_state_create_info.attachmentCount = 0;
            color_blend_state_create_info.pAttachments = nullptr;
        }

        pipeline_create_info.pColorBlendState = &color_blend_state_create_info;

        VkDynamicState dynamic_states[] = {
            VK_DYNAMIC_STATE_VIEWPORT,
            VK_DYNAMIC_STATE_SCISSOR,
            VK_DYNAMIC_STATE_LINE_WIDTH,
        };

        VkPipelineDynamicStateCreateInfo dynamic_state_create_info = {};
        dynamic_state_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dynamic_state_create_info.pDynamicStates = dynamic_states;
        dynamic_state_create_info.dynamicStateCount = sizeof(dynamic_states) / sizeof(dynamic_states[0]);
        pipeline_create_info.pDynamicState = &dynamic_state_create_info;

        // Vertices are now fetched from a storage buffer
        VkPipelineVertexInputStateCreateInfo vertex_input_state_create_info = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        pipeline_create_info.pVertexInputState = &vertex_input_state_create_info;

        VkPipelineInputAssemblyStateCreateInfo input_assembly_state_create_info = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        input_assembly_state_create_info.primitiveRestartEnable = VK_FALSE;
        input_assembly_state_create_info.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        pipeline_create_info.pInputAssemblyState = &input_assembly_state_create_info;

        pipeline_create_info.layout = pipeline_layout;
        pipeline_create_info.stageCount = (u32)shader_stage_count;
        pipeline_create_info.pStages = &pipeline_shader_stage_create_infos[0];
        pipeline_create_info.pTessellationState = 0;

#if KRAFT_ENABLE_VK_DYNAMIC_RENDERING
        const VkFormat color_format = VK_FORMAT_R8G8B8A8_UNORM;

        VkPipelineRenderingCreateInfo rendering_create_info = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
        rendering_create_info.colorAttachmentCount = variant.has_color_output ? 1 : 0;
        rendering_create_info.pColorAttachmentFormats = variant.has_color_output ? &color_format : nullptr;
        rendering_create_info.depthAttachmentFormat = variant.has_depth_output ? VK_FORMAT_D32_SFLOAT : VK_FORMAT_UNDEFINED;
        pipeline_create_info.pNext = &rendering_create_info;
        pipeline_create_info.renderPass = NULL;
#else
        pipeline_create_info.renderPass = g_context.main_render_pass.handle;
#endif

        pipeline_create_info.subpass = 0;
        pipeline_create_info.basePipelineHandle = VK_NULL_HANDLE;
        pipeline_create_info.basePipelineIndex = -1;

        VkPipeline pipeline;
        KRAFT_VK_CHECK(vkCreateGraphicsPipelines(g_context.logical_device.handle, VK_NULL_HANDLE, 1, &pipeline_create_info, g_context.allocation_callbacks, &pipeline));
        KASSERT(pipeline);

        String8 debug_pipeline_name = StringCat(scratch.arena, shader_effect_name, String8Raw("_"));
        debug_pipeline_name = StringCat(scratch.arena, debug_pipeline_name, variant.name);
        debug_pipeline_name = StringCat(scratch.arena, debug_pipeline_name, String8Raw("Pipeline"));
        KRAFT_RENDERER_SET_OBJECT_NAME(pipeline, VK_OBJECT_TYPE_PIPELINE, debug_pipeline_name.str);

        internal_shader_data->pipelines[v] = pipeline;

        // Release shader modules for this variant
        for (int j = 0; j < shader_stage_count; j++) {
            vkDestroyShaderModule(g_context.logical_device.handle, shader_modules[j], g_context.allocation_callbacks);
        }
    }

    shader->RendererData = internal_shader_data;

    ScratchEnd(scratch);
}

void VulkanRendererBackend::DestroyRenderPipeline(Shader* shader) {
    if (shader->RendererData) {
        vkDeviceWaitIdle(g_context.logical_device.handle);
        VulkanShader* vulkan_shader_data = (VulkanShader*)shader->RendererData;

        for (u32 i = 0; i < vulkan_shader_data->pipeline_count; i++) {
            vkDestroyPipeline(g_context.logical_device.handle, vulkan_shader_data->pipelines[i], g_context.allocation_callbacks);
        }

        vkDestroyPipelineLayout(g_context.logical_device.handle, vulkan_shader_data->pipeline_layout, g_context.allocation_callbacks);

        Free(vulkan_shader_data->pipelines, sizeof(VkPipeline) * vulkan_shader_data->pipeline_count, MEMORY_TAG_RENDERER);
        Free(shader->RendererData, sizeof(VulkanShader), MEMORY_TAG_RENDERER);
        shader->RendererData = 0;
    }
}

void VulkanRendererBackend::UseShader(const Shader* shader, u32 variant_index) {
    VulkanShader* vulkan_shader_data = (VulkanShader*)shader->RendererData;
    KASSERT(variant_index < vulkan_shader_data->pipeline_count);
    VkPipeline           pipeline = vulkan_shader_data->pipelines[variant_index];
    VulkanCommandBuffer* gpu_cmd_buffer = VulkanResourceManagerApi::GetCommandBuffer(g_context.active_command_buffer);

    vkCmdBindPipeline(gpu_cmd_buffer->resource, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
}

void VulkanRendererBackend::ApplyGlobalShaderProperties(Shader* shader, Handle<Buffer> ubo_buffer, Handle<Buffer> materials_buffer) {
    VulkanCommandBuffer* cmd_buffer = VulkanResourceManagerApi::GetCommandBuffer(g_context.active_command_buffer);
    VulkanShader*        shader_data = (VulkanShader*)shader->RendererData;

    VkBuffer               gpu_buffer = VulkanResourceManagerApi::GetBuffer(ubo_buffer)->handle;
    VkDescriptorBufferInfo global_data_buffer_info = {};
    global_data_buffer_info.buffer = gpu_buffer;
    global_data_buffer_info.offset = 0;
    global_data_buffer_info.range = VK_WHOLE_SIZE;

    u32                  count = 0;
    VkWriteDescriptorSet descriptor_write_info[3] = {};
    descriptor_write_info[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    descriptor_write_info[0].descriptorCount = 1;
    descriptor_write_info[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    descriptor_write_info[0].dstBinding = 0;
    descriptor_write_info[0].dstArrayElement = 0;
    descriptor_write_info[0].pBufferInfo = &global_data_buffer_info;
    count++;

    // Collect all active samplers into an array for binding
    VkSampler active_samplers[KRAFT_VULKAN_MAX_SAMPLERS_ALLOWED];
    u32       sampler_count = VulkanResourceManagerApi::GetActiveSamplers(active_samplers, KRAFT_VULKAN_MAX_SAMPLERS_ALLOWED);

    VkDescriptorImageInfo sampler_image_infos[KRAFT_VULKAN_MAX_SAMPLERS_ALLOWED];
    for (u32 i = 0; i < sampler_count; i++) {
        sampler_image_infos[i].sampler = active_samplers[i];
        sampler_image_infos[i].imageLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        sampler_image_infos[i].imageView = VK_NULL_HANDLE;
    }

    descriptor_write_info[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    descriptor_write_info[1].descriptorCount = sampler_count;
    descriptor_write_info[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    descriptor_write_info[1].dstBinding = 1;
    descriptor_write_info[1].dstArrayElement = 0;
    descriptor_write_info[1].pImageInfo = sampler_image_infos;
    count++;

    VulkanBuffer*          materials_gpu_buffer = VulkanResourceManagerApi::GetBuffer(materials_buffer);
    VkDescriptorBufferInfo materials_buffer_info = {};
    if (materials_gpu_buffer) {
        materials_buffer_info.buffer = materials_gpu_buffer->handle;
        materials_buffer_info.range = VK_WHOLE_SIZE;

        descriptor_write_info[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        descriptor_write_info[2].descriptorCount = 1;
        descriptor_write_info[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        descriptor_write_info[2].dstBinding = 2;
        descriptor_write_info[2].dstArrayElement = 0;
        descriptor_write_info[2].pBufferInfo = &materials_buffer_info;
        count++;
    }

    vkCmdPushDescriptorSetKHR(cmd_buffer->resource, VK_PIPELINE_BIND_POINT_GRAPHICS, shader_data->pipeline_layout, 0, count, &descriptor_write_info[0]);
    vkCmdBindDescriptorSets(cmd_buffer->resource, VK_PIPELINE_BIND_POINT_GRAPHICS, shader_data->pipeline_layout, 2, 1, &g_context.global_textures_descriptor_set, 0, nullptr);
}

void VulkanRendererBackend::ApplyLocalShaderProperties(Shader* shader, void* data) {
    VulkanCommandBuffer* cmd_buffer = VulkanResourceManagerApi::GetCommandBuffer(g_context.active_command_buffer);
    VulkanShader*        shader_data = (VulkanShader*)shader->RendererData;

    vkCmdPushConstants(cmd_buffer->resource, shader_data->pipeline_layout, VK_SHADER_STAGE_ALL, 0, 128, data);
}

void VulkanRendererBackend::UpdateTextures(Handle<Texture>* textures, u64 texture_count) {
    for (u32 i = 0; i < texture_count; i++) {
        VulkanTexture*        texture = VulkanResourceManagerApi::GetTexture(textures[i]);
        VkDescriptorImageInfo image_info = {};
        image_info.imageView = texture->view;
        image_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkWriteDescriptorSet write_descriptor_set = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write_descriptor_set.dstSet = g_context.global_textures_descriptor_set;
        write_descriptor_set.dstBinding = 0;
        write_descriptor_set.dstArrayElement = textures[i].GetIndex();
        write_descriptor_set.descriptorCount = 1;
        write_descriptor_set.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        write_descriptor_set.pImageInfo = &image_info;

        vkUpdateDescriptorSets(g_context.logical_device.handle, 1, &write_descriptor_set, 0, nullptr);
    }
}

void VulkanRendererBackend::DrawGeometryData(GeometryDrawData draw_data, Handle<Buffer> index_buffer_handle) {
    VulkanCommandBuffer* cmd_buffer = VulkanResourceManagerApi::GetCommandBuffer(g_context.active_command_buffer);
    VulkanBuffer*        index_buffer = VulkanResourceManagerApi::GetBuffer(index_buffer_handle);

    vkCmdBindIndexBuffer(cmd_buffer->resource, index_buffer->handle, draw_data.IndexBufferOffset, VK_INDEX_TYPE_UINT32);
    vkCmdDrawIndexed(cmd_buffer->resource, draw_data.IndexCount, 1, 0, 0, 0);
}

static bool UploadDataToGPU(VulkanContext* context, Handle<Buffer> dst_buffer, u32 dst_buffer_offset, const void* data, u32 size) {
    BufferView staging_buffer = ResourceManager->CreateTempBuffer(size);
    MemCpy(staging_buffer.Ptr, data, size);

    ResourceManager->UploadBuffer({
        .DstBuffer = dst_buffer,
        .SrcBuffer = staging_buffer.GPUBuffer,
        .SrcSize = size,
        .DstOffset = dst_buffer_offset,
        .SrcOffset = staging_buffer.Offset,
    });

    return true;
}

bool VulkanRendererBackend::CreateGeometry(const GeometryDescription& description) {
    if (description.Vertices && description.VertexCount > 0) {
        u32 vertex_data_size = description.VertexSize * description.VertexCount;
        UploadDataToGPU(&g_context, description.VertexBuffer, description.VertexBufferOffset, description.Vertices, vertex_data_size);
    }

    if (description.Indices && description.IndexCount > 0) {
        u32 index_data_size = description.IndexSize * description.IndexCount;
        UploadDataToGPU(&g_context, description.IndexBuffer, description.IndexBufferOffset, description.Indices, index_data_size);
    }

    return true;
}

bool VulkanRendererBackend::UpdateGeometry(const GeometryDescription& description) {
    u32 vertex_data_size = description.VertexSize * description.VertexCount;
    UploadDataToGPU(&g_context, description.VertexBuffer, description.VertexBufferOffset, description.Vertices, vertex_data_size);

    if (description.Indices && description.IndexCount > 0) {
        u32 index_data_size = description.IndexSize * description.IndexCount;
        UploadDataToGPU(&g_context, description.IndexBuffer, description.IndexBufferOffset, description.Indices, index_data_size);
    }

    return true;
}

void VulkanRendererBackend::BeginSurface(RenderSurface* surface) {
    Handle<CommandBuffer> cmd_buffer_handle = surface->cmd_buffers[g_context.current_swapchain_image_index];
    g_context.active_command_buffer = cmd_buffer_handle;
    VulkanCommandBuffer* gpu_cmd_buffer = VulkanResourceManagerApi::GetCommandBuffer(cmd_buffer_handle);
    VulkanResetCommandBuffer(gpu_cmd_buffer);
    VulkanBeginCommandBuffer(gpu_cmd_buffer, false, false, false);

    // Transition the attachments to the right format
    // Before rendering, they must be in VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL
    if (surface->depth_pass) {
        ImageBarrier(
            VulkanResourceManagerApi::GetTexture(surface->depth_pass)->image,
            VK_DEPENDENCY_BY_REGION_BIT,
            {
                .src_stage_mask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                .dst_stage_mask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
                .src_access_mask = 0,
                .dst_access_mask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                .old_layout = VK_IMAGE_LAYOUT_UNDEFINED,
                .new_layout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
                .aspect_mask = VK_IMAGE_ASPECT_DEPTH_BIT,
                .base_mip_level = 0,
                .level_count = VK_REMAINING_MIP_LEVELS,
            }
        );
    }

    // Gbuffer target
    if (surface->color_pass) {
        ImageBarrier(
            VulkanResourceManagerApi::GetTexture(surface->color_pass)->image,
            VK_DEPENDENCY_BY_REGION_BIT,
            {
                .src_stage_mask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                .dst_stage_mask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                .src_access_mask = 0,
                .dst_access_mask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                .old_layout = VK_IMAGE_LAYOUT_UNDEFINED,
                .new_layout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
                .aspect_mask = VK_IMAGE_ASPECT_COLOR_BIT,
                .base_mip_level = 0,
                .level_count = VK_REMAINING_MIP_LEVELS,
            }
        );
    }

#if KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    VkRenderingInfo rendering_info = {VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering_info.renderArea.extent.width = g_context.framebuffer_width;
    rendering_info.renderArea.extent.height = g_context.framebuffer_height;
    rendering_info.layerCount = 1;

    VkRenderingAttachmentInfo color_attachment_info = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    if (surface->color_pass) {
        VkImageView color_pass_view = VulkanResourceManagerApi::GetTexture(surface->color_pass)->view;
        color_attachment_info.imageView = color_pass_view;
        color_attachment_info.imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
        color_attachment_info.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color_attachment_info.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        // color_attachment_info.clearValue.color =  {{0x1a / 255.0f, 0x1a / 255.0f, 0x1a / 255.0f, 1.0f}};
        color_attachment_info.clearValue.color = {{0x1a / 255.0f, 0x1a / 255.0f, 0x1a / 255.0f, 1.0f}};

        rendering_info.colorAttachmentCount = 1;
        rendering_info.pColorAttachments = &color_attachment_info;
    }

    VkRenderingAttachmentInfo depth_attachment_info = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    if (surface->depth_pass) {
        VkImageView depth_pass_view = VulkanResourceManagerApi::GetTexture(surface->depth_pass)->view;
        depth_attachment_info.imageView = depth_pass_view;
        depth_attachment_info.imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
        depth_attachment_info.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depth_attachment_info.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        depth_attachment_info.clearValue.depthStencil = {1.f, 0};
        rendering_info.pDepthAttachment = &depth_attachment_info;
    }

    vkCmdBeginRendering(gpu_cmd_buffer->resource, &rendering_info);
#else
    RenderPass*           render_pass = g_resource_manager->GetRenderPassMetadata(render_pass_handle);
    VulkanRenderPass*     gpu_render_pass = VulkanResourceManagerApi::GetRenderPass(render_pass);
    VkRenderPassBeginInfo render_pass_begin_info = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    render_pass_begin_info.framebuffer = gpu_render_pass->framebuffer.handle;
    render_pass_begin_info.renderPass = gpu_render_pass->handle;
    render_pass_begin_info.renderArea.offset.x = 0;
    render_pass_begin_info.renderArea.offset.y = 0;
    render_pass_begin_info.renderArea.extent.width = (u32)render_pass->Dimensions.x;
    render_pass_begin_info.renderArea.extent.height = (u32)render_pass->Dimensions.y;

    VkClearValue clear_values[32] = {};
    u32          color_values_index = 0;
    for (int i = 0; i < render_pass->ColorTargets.Size(); i++) {
        ColorTarget target = render_pass->ColorTargets[i];
        clear_values[i].color.f32[0] = target.ClearColor.r;
        clear_values[i].color.f32[1] = target.ClearColor.g;
        clear_values[i].color.f32[2] = target.ClearColor.b;
        clear_values[i].color.f32[3] = target.ClearColor.a;

        color_values_index++;
    }

    clear_values[color_values_index].depthStencil.depth = render_pass->DepthTarget.Depth;
    clear_values[color_values_index].depthStencil.stencil = render_pass->DepthTarget.Stencil;
    color_values_index++;

    render_pass_begin_info.clearValueCount = color_values_index;
    render_pass_begin_info.pClearValues = clear_values;

    // TODO: Figure out how to handle "Contents" parameter
    vkCmdBeginRenderPass(gpu_render_pass->Resource, &render_pass_begin_info, VK_SUBPASS_CONTENTS_INLINE);
#endif
    gpu_cmd_buffer->state = VULKAN_COMMAND_BUFFER_STATE_IN_RENDER_PASS;

    VkViewport viewport = {};
    viewport.width = (f32)surface->width;
    viewport.height = (f32)surface->height;
    viewport.maxDepth = 1.0f;

    vkCmdSetViewport(gpu_cmd_buffer->resource, 0, 1, &viewport);

    VkRect2D scissor = {};
    scissor.extent = {surface->width, surface->height};

    vkCmdSetScissor(gpu_cmd_buffer->resource, 0, 1, &scissor);

    g_backend_state.buffers_to_submit[g_backend_state.buffers_to_submit_num] = gpu_cmd_buffer->resource;
    g_backend_state.buffers_to_submit_num++;
}

void VulkanRendererBackend::EndSurface(RenderSurface* surface) {
    Handle<CommandBuffer> cmd_buffer_handle = surface->cmd_buffers[g_context.current_swapchain_image_index];
    VulkanCommandBuffer*  gpu_cmd_buffer = VulkanResourceManagerApi::GetCommandBuffer(cmd_buffer_handle);

#if KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    vkCmdEndRendering(gpu_cmd_buffer->resource);
#else
    vkCmdEndRenderPass(gpu_cmd_buffer->resource);
#endif

    // VkMemoryBarrier2 MemoryBarrier = { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
    // MemoryBarrier.srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    // MemoryBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    // MemoryBarrier.dstStageMask = VK_PIPELINE_STAGE_HOST_BIT;
    // MemoryBarrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;

    // VkDependencyInfo DependencyInfo = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
    // DependencyInfo.memoryBarrierCount = 1;
    // DependencyInfo.pMemoryBarriers = &MemoryBarrier;

    // vkCmdPipelineBarrier2(gpu_cmd_buffer->resource, &DependencyInfo);

    // Now we must transition the surface attachments to the format the user expects them to be in
    if (surface->depth_pass) {
        ImageBarrier(
            VulkanResourceManagerApi::GetTexture(surface->depth_pass)->image,
            VK_DEPENDENCY_BY_REGION_BIT,
            {
                .src_stage_mask = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                .dst_stage_mask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                .src_access_mask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                .dst_access_mask = VK_ACCESS_SHADER_READ_BIT,
                .old_layout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
                .new_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                .aspect_mask = VK_IMAGE_ASPECT_DEPTH_BIT,
                .base_mip_level = 0,
                .level_count = VK_REMAINING_MIP_LEVELS,
            }
        );
    }

    // Gbuffer target
    if (surface->color_pass) {
        ImageBarrier(
            VulkanResourceManagerApi::GetTexture(surface->color_pass)->image,
            VK_DEPENDENCY_BY_REGION_BIT,
            {
                .src_stage_mask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                .dst_stage_mask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                .src_access_mask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                .dst_access_mask = VK_ACCESS_SHADER_READ_BIT,
                .old_layout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
                .new_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                .aspect_mask = VK_IMAGE_ASPECT_COLOR_BIT,
                .base_mip_level = 0,
                .level_count = VK_REMAINING_MIP_LEVELS,
            }
        );
    }

    VulkanEndCommandBuffer(gpu_cmd_buffer);
    VulkanSetCommandBufferSubmitted(gpu_cmd_buffer);
}

void VulkanRendererBackend::CmdSetCustomBuffer(Shader* shader, Handle<Buffer> buffer, u32 set_idx, u32 binding_idx) {
    VulkanCommandBuffer* cmd_buffer = VulkanResourceManagerApi::GetCommandBuffer(g_context.active_command_buffer);
    VulkanShader*        shader_data = (VulkanShader*)shader->RendererData;

    VkBuffer               buffer_handle = VulkanResourceManagerApi::GetBuffer(buffer)->handle;
    VkDescriptorBufferInfo info = {};
    info.buffer = buffer_handle;
    info.offset = 0;
    info.range = VK_WHOLE_SIZE;

    VkWriteDescriptorSet write_info = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write_info.descriptorCount = 1;
    write_info.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    write_info.dstBinding = binding_idx;
    write_info.pBufferInfo = &info;
    write_info.dstSet = shader_data->descriptor_sets[set_idx - (KRAFT_VULKAN_NUM_CUSTOM_DESCRIPTOR_SETS - 1)];

    vkUpdateDescriptorSets(g_context.logical_device.handle, 1, &write_info, 0, 0);
    vkCmdBindDescriptorSets(
        cmd_buffer->resource,
        VK_PIPELINE_BIND_POINT_GRAPHICS,
        shader_data->pipeline_layout,
        set_idx,
        1,
        &shader_data->descriptor_sets[set_idx - (KRAFT_VULKAN_NUM_CUSTOM_DESCRIPTOR_SETS - 1)],
        0,
        nullptr
    );
}

void VulkanRendererBackend::BindBindGroup(Shader* shader, Handle<BindGroup> bind_group) {
    VulkanCommandBuffer* cmd_buffer = VulkanResourceManagerApi::GetCommandBuffer(g_context.active_command_buffer);
    VulkanShader*        shader_data = (VulkanShader*)shader->RendererData;
    VulkanBindGroup*     vk_bind_group = VulkanResourceManagerApi::GetBindGroup(bind_group);
    BindGroup*           metadata = VulkanResourceManagerApi::GetBindGroupMetadata(bind_group);

    vkCmdBindDescriptorSets(cmd_buffer->resource, VK_PIPELINE_BIND_POINT_GRAPHICS, shader_data->pipeline_layout, metadata->set_index, 1, &vk_bind_group->set, 0, nullptr);
}

static void ImageBarrier(VkImage image, VkDependencyFlags dependency_flags, VulkanImageBarrierDescription description) {
    VulkanCommandBuffer*  cmd_buffer = VulkanResourceManagerApi::GetCommandBuffer(g_context.active_command_buffer);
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

    vkCmdPipelineBarrier2(cmd_buffer->resource, &dependency_info);
}

// void VulkanRendererBackend::ImageBarrier(Handle<Texture> texture, VkDependencyFlags dependency_flags, VulkanImageBarrierDescription description)
// {
//     VkImage image = VulkanResourceManagerApi::GetTexture(texture)->Image;
//     ImageBarrier(image, dependency_flags, description);
// }

#ifdef KRAFT_RENDERER_DEBUG
static VkBool32
DebugUtilsMessenger(VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT types, const VkDebugUtilsMessengerCallbackDataEXT* callback_data, void* user_data) {
    switch (severity) {
    case VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT: {
        printf("%s\n", callback_data->pMessage);
        fflush(stdout);
    } break;

    case VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT: {
        KWARN("%s", callback_data->pMessage);
    } break;

    case VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT: {
        KDEBUG("%s", callback_data->pMessage);
    } break;

    case VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT: {
        KDEBUG("%s", callback_data->pMessage);
    } break;

    case VK_DEBUG_UTILS_MESSAGE_SEVERITY_FLAG_BITS_MAX_ENUM_EXT: break;
    }

    return VK_FALSE;
}

static void SetObjectName(u64 object, VkObjectType object_type, const char* name) {
    VkDebugUtilsObjectNameInfoEXT name_info = {};
    name_info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT;
    name_info.objectType = object_type;
    name_info.objectHandle = object;
    name_info.pObjectName = name;
    vkSetDebugUtilsObjectNameEXT(g_context.logical_device.handle, &name_info);
}
#endif

bool CreateBuffers() {
    return true;
}

void CreateCommandBuffers() {
    for (u32 i = 0; i < g_context.swapchain.image_count; ++i) {
        g_context.graphics_command_buffers[i] = g_resource_manager->CreateCommandBuffer({
            .DebugName = "MainCmdBuffer",
            .CommandPool = g_context.graphics_command_pool,
            .Primary = true,
        });
    }

    KDEBUG("[VulkanRendererBackend::Init]: Graphics command buffers created");
}

void DestroyCommandBuffers() {
    for (u32 i = 0; i < g_context.swapchain.image_count; ++i) {
        if (g_context.graphics_command_buffers[i]) {
            g_resource_manager->DestroyCommandBuffer(g_context.graphics_command_buffers[i]);
        }
    }
}

#if !KRAFT_ENABLE_VK_DYNAMIC_RENDERING
void CreateFramebuffers(VulkanSwapchain* swapchain, VulkanRenderPass* render_pass) {
    if (!swapchain->framebuffers) {
        arrsetlen(swapchain->framebuffers, swapchain->image_count);
        MemZero(swapchain->framebuffers, sizeof(VulkanFramebuffer) * swapchain->image_count);
    }

    VkImageView attachments[] = {0, VulkanResourceManagerApi::GetTexture(swapchain->depth_attachment)->view};
    for (u32 i = 0; i < swapchain->image_count; ++i) {
        if (swapchain->framebuffers[i].handle) {
            VulkanDestroyFramebuffer(&g_context, &swapchain->framebuffers[i]);
        }

        attachments[0] = swapchain->image_views[i];
        VulkanCreateFramebuffer(&g_context, g_context.framebuffer_width, g_context.framebuffer_height, render_pass, attachments, KRAFT_C_ARRAY_SIZE(attachments), &swapchain->framebuffers[i]);
    }
}

void DestroyFramebuffers(VulkanSwapchain* swapchain) {
    if (swapchain->framebuffers) {
        for (int i = 0; i < arrlen(swapchain->framebuffers); ++i) {
            VulkanDestroyFramebuffer(&g_context, &swapchain->framebuffers[i]);
        }
    }

    arrfree(swapchain->framebuffers);
}
#endif

} // namespace kraft::r
