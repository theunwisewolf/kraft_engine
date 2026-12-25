#pragma once

#include <containers/kraft_array.h>
#include <core/kraft_core_includes.h>

// 1: the Vulkan backend draws with dynamic rendering, without VkRenderPass or VkFramebuffer objects
// 0: it draws with render passes and framebuffers, and each RenderSurface keeps a render pass
#ifndef KRAFT_ENABLE_VK_DYNAMIC_RENDERING
#define KRAFT_ENABLE_VK_DYNAMIC_RENDERING 1
#endif

// Frames the CPU can record ahead of the GPU; per-frame resources have this many copies
#define KRAFT_RENDERER_MAX_FRAMES_IN_FLIGHT 3

// Most sets a pipeline can have, and bindings each of them can have
#define KRAFT_RENDERER_MAX_SETS 8
#define KRAFT_RENDERER_MAX_BINDINGS_PER_SET 16
// Most entries CreateBindGroup, UpdateBindGroup and SetBindings take at once; every slot of an array is an entry
#define KRAFT_RENDERER_MAX_BIND_GROUP_ENTRIES 32

// The binding in set 0 that shaders read materials from
#define KRAFT_RENDERER_MATERIALS_BINDING 2

// A material keeps a sampler's index in the top 4 bits of its texture id
#define KRAFT_RENDERER_MAX_SAMPLERS 16

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"

namespace kraft {

struct Texture;
struct TextureSampler;
struct Material;
struct Geometry;
struct Shader;
struct ShaderUniform;
struct World;
struct ArenaAllocator;
struct RendererOptions;
struct FrameCapture;

namespace r {

struct RenderPass;
struct CommandBuffer;
struct Buffer;
struct RenderSurface;
struct BindGroup;
struct Pipeline;
struct GraphicsFrame;

// Templated only for type-safety
template <typename T> struct Handle
{
private:
    u16 index;
    u16 generation;

    template <typename U, typename V> friend struct Pool;
    Handle(u16 index, u16 generation) : index(index), generation(generation) {}

public:
    Handle() : index(0), generation(0xffff) {}

    static Handle Invalid() {
        return Handle(0, 0xffff);
    }

    bool IsInvalid() const {
        return this->generation == 0xffff;
    }

    explicit operator bool() const {
        return this->generation != 0xffff;
    }

    bool operator==(const Handle<T> other) const {
        return other.generation == generation && other.index == index;
    }

    bool operator!=(const Handle<T> other) const {
        return other.generation != generation || other.index != index;
    }

    u16 GetIndex() const {
        return index;
    }

    u16 GetGeneration() const {
        return generation;
    }
};

struct ShaderEffect;

enum RenderQueue
{
    RENDER_QUEUE_BACKGROUND = 0,
    RENDER_QUEUE_OPAQUE = 1000,
    RENDER_QUEUE_TRANSPARENT = 2000,
    RENDER_QUEUE_OVERLAY = 3000,
};

struct DrawConstants
{
    mat4 model; // 64 bytes
    vec2 mouse_position; //  8 bytes
    u32  entity_id; //  4 bytes
    u32  material_idx; //  4 bytes
    u64  vertex_address; //  8 bytes — BDA pointer to this draw's vertex data

    // Pad to 128 bytes
    u8 _pad[40];
};

struct Draw
{
    u64               sort_key;
    Handle<Buffer>    index_buffer;
    DrawConstants*    draw_constants;
    Handle<BindGroup> custom_bind_group;
    u32               index_offset;
    u32               index_count;
    u16               pipeline_id;
};

struct alignas(16) GlobalShaderData
{
    union
    {
        struct alignas(16)
        {
            mat4 ViewProjection; // 64
            mat4 LightViewProjection; // 64
            vec3 GlobalLightPosition; // 12
            f32  Time; // 4
            vec4 GlobalLightColor; // 16
            vec3 CameraPosition; // 12
            f32  DeltaTime; // 4
            f32  Exposure; // 4
            f32  Saturation; // 4
            f32  VignetteStrength; // 4
            f32  VignetteRadius; // 4
            f32  Contrast; // 4
            f32  Warmth; // 4
            f32  ScreenWidth; // 4
            f32  ScreenHeight; // 4
        };

        char _[256];
    };
};

struct GeometryDrawData
{
    u32 IndexCount;
    u32 IndexBufferOffset; // Byte offset into the index buffer
    u32 VertexByteOffset; // Byte offset into the vertex buffer — baked into BDA pointer
};

struct Renderable
{
    Mat4f             ModelMatrix;
    Material*         MaterialInstance;
    GeometryDrawData  DrawData;
    u32               EntityId;
    Handle<BindGroup> CustomBindGroup;
    // Optional: override the global static vertex/index buffers.
    // Set these when submitting dynamic geometry (e.g. text, particles).
    // When invalid (default), Submit uses the global static SSBO/index buffer.
    Handle<Buffer>    VertexBuffer;
    Handle<Buffer>    IndexBuffer;
};

// Returned by RendererFrontend::AllocateDynamicGeometry.
// Write your vertex/index data to vertex_ptr/index_ptr (CPU-mapped GPU memory).
// CPU pointers are valid until end of frame. No free needed.
struct DynamicGeometryAllocation
{
    Handle<Buffer> vertex_buffer;
    Handle<Buffer> index_buffer;
    u32            vertex_byte_offset; // byte offset where this allocation starts in the vertex buffer
    u32            index_byte_offset; // byte offset where this allocation starts in the index buffer
    void*          vertex_ptr; // CPU pointer — write your vertices here
    void*          index_ptr; // CPU pointer — write your indices here
    u32            vertex_count;
    u32            index_count;
    u32            vertex_stride;

    GeometryDrawData AsDrawData() const {
        return {
            .IndexCount = index_count,
            .IndexBufferOffset = index_byte_offset,
            .VertexByteOffset = vertex_byte_offset,
        };
    }
};

struct RenderPacket
{
    Mat4f ProjectionMatrix;
    Mat4f ViewMatrix;
};

struct RendererBackend
{
    // Lowers options->msaa_samples to what the GPU supports
    bool (*Init)(ArenaAllocator* arena, RendererOptions* options);
    bool (*Shutdown)();
    // Starts a frame at the window's current size
    // Returns false if there's nothing to draw into, such as when the window is minimized; skip the frame then
    bool (*BeginFrame)(GraphicsFrame* out_frame);
    // Draws the overlay, submits the frame and shows it
    // When capture isn't null, the frame is also read back into it; capture->pixels stays null when that fails
    bool (*EndFrame)(FrameCapture* capture);
};

struct Vertex2D
{
    Vec2f Position;
    Vec2f UV;
    Vec4f Color;
};

struct Vertex3D
{
    Vec3f Position;
    Vec2f UV;
    Vec3f Normal;
    Vec4f Tangent; // xyz = tangent direction, w = bitangent sign
};

struct ShaderDataType
{
    enum Enum : u8
    {
        Float,
        Float2,
        Float3,
        Float4,
        Mat4,
        Byte,
        Byte4N,
        UByte,
        UByte4N,
        Short2,
        Short2N,
        Short4,
        Short4N,
        UInt,
        UInt2,
        UInt4,
        TextureID,
        Count
    } UnderlyingType;

    u16                ArraySize = 1;
    static const char* String(Enum Value) {
        static const char* Strings[] = {
            "Float",
            "Float2",
            "Float3",
            "Float4",
            "Mat4",
            "Byte",
            "Byte4N",
            "UByte",
            "UByte4N",
            "Short2",
            "Short2N",
            "Short4",
            "Short4N",
            "UInt",
            "UInt2",
            "UInt4",
            "TextureID",
            "Count",
        };

        return (Value < Enum::Count ? Strings[(int)Value] : "Unsupported");
    }

    static u64 SizeOf(ShaderDataType Value) {
        switch (Value.UnderlyingType) {
            case Float:     return 1 * sizeof(f32) * Value.ArraySize;
            case Float2:    return 2 * sizeof(f32) * Value.ArraySize;
            case Float3:    return 3 * sizeof(f32) * Value.ArraySize;
            case Float4:    return 4 * sizeof(f32) * Value.ArraySize;
            case Mat4:      return 16 * sizeof(f32) * Value.ArraySize;
            case Byte:      return 1 * sizeof(byte) * Value.ArraySize;
            case Byte4N:    return 4 * sizeof(byte) * Value.ArraySize;
            case UByte:     return 4 * sizeof(byte) * Value.ArraySize;
            case UByte4N:   return 4 * sizeof(byte) * Value.ArraySize;
            case Short2:    return 2 * sizeof(i16) * Value.ArraySize;
            case Short2N:   return 2 * sizeof(i16) * Value.ArraySize;
            case Short4:    return 4 * sizeof(i16) * Value.ArraySize;
            case Short4N:   return 4 * sizeof(i16) * Value.ArraySize;
            case UInt:      return 1 * sizeof(u32) * Value.ArraySize;
            case UInt2:     return 2 * sizeof(u32) * Value.ArraySize;
            case UInt4:     return 4 * sizeof(u32) * Value.ArraySize;
            case TextureID: return sizeof(u32);
            case Count:     return 0;
        }

        return 0;
    }

    static u64 GetAlignment(ShaderDataType Value) {
        switch (Value.UnderlyingType) {
            case Float:     return 4;
            case Float2:    return 8;
            case Float3:    return 16;
            case Float4:    return 16;
            case Mat4:      return 16;
            case Byte:      return 1;
            case Byte4N:    return 4;
            case UByte:     return 1;
            case UByte4N:   return 4;
            case Short2:    return 4;
            case Short2N:   return 4;
            case Short4:    return 8;
            case Short4N:   return 8;
            case UInt:      return 4;
            case UInt2:     return 8;
            case UInt4:     return 16;
            case TextureID: return 4;
            case Count:     return 1;
        }

        return 0;
    }

    KRAFT_INLINE static ShaderDataType WithType(ShaderDataType::Enum Type) {
        return ShaderDataType{
            .UnderlyingType = Type,
            .ArraySize = 1,
        };
    }

    KRAFT_INLINE static ShaderDataType Invalid() {
        return ShaderDataType{
            .UnderlyingType = Count,
            .ArraySize = 0,
        };
    }

    KRAFT_INLINE bool IsInvalid() {
        return this->UnderlyingType == Count;
    }

    KRAFT_INLINE bool operator==(const ShaderDataType Other) {
        return this->UnderlyingType == Other.UnderlyingType && this->ArraySize == Other.ArraySize;
    }
};

namespace VertexInputRate {
enum Enum
{
    PerVertex,
    PerInstance,
    Count
};

static const char* Strings[] = {
    "PerVertex",
    "PerInstance",
    "Count",
};

static const char* String(Enum Value) {
    return (Value < Enum::Count ? Strings[(int)Value] : "Unsupported");
}
} // namespace VertexInputRate

namespace ResourceType {
// Saved as numbers in .bkfx files, so only add new ones at the end
enum Enum
{
    CombinedTextureSampler,
    UniformBuffer,
    StorageBuffer,
    ConstantBuffer,
    Sampler,
    Texture,
    Count,
};

static const char* Strings[] = {
    "CombinedTextureSampler",
    "UniformBuffer",
    "StorageBuffer",
    "ConstantBuffer",
    "Sampler",
    "Texture",
    "Count",
};

static const char* String(Enum Value) {
    return (Value < Enum::Count ? Strings[(int)Value] : "Unsupported");
}
} // namespace ResourceType

namespace PolygonMode {
enum Enum
{
    Fill,
    Line,
    Point,
    Count
};

static String8 strings[] = {
    S("Fill"),
    S("Line"),
    S("Point"),
};

static String8 String(Enum value) {
    return (value < Enum::Count ? strings[(int)value] : S("Unsupported"));
}
} // namespace PolygonMode

namespace CompareOp {
enum Enum
{
    Never,
    Less,
    Equal,
    LessOrEqual,
    Greater,
    NotEqual,
    GreaterOrEqual,
    Always,
    Count,
};

static String8 strings[] = {
    S("Never"),
    S("Less"),
    S("Equal"),
    S("LessOrEqual"),
    S("Greater"),
    S("NotEqual"),
    S("GreaterOrEqual"),
    S("Always"),
    S("Count"),
};

static String8 String(Enum value) {
    return (value < Enum::Count ? strings[(int)value] : String8Raw("Unsupported"));
}
} // namespace CompareOp

namespace BlendFactor {
enum Enum : int
{
    Zero,
    One,
    SrcColor,
    OneMinusSrcColor,
    DstColor,
    OneMinusDstColor,
    SrcAlpha,
    OneMinusSrcAlpha,
    DstAlpha,
    OneMinusDstAlpha,
    Count
};

static String8 strings[] = {
    S("Zero"),
    S("One"),
    S("SrcColor"),
    S("OneMinusSrcColor"),
    S("DstColor"),
    S("OneMinusDstColor"),
    S("SrcAlpha"),
    S("OneMinusSrcAlpha"),
    S("DstAlpha"),
    S("OneMinusDstAlpha"),
    S("Count"),
};

static String8 String(Enum value) {
    return (value < Enum::Count ? strings[(int)value] : String8Raw("Unsupported"));
}
} // namespace BlendFactor

namespace BlendOp {
enum Enum : int
{
    Add,
    Subtract,
    ReverseSubtract,
    Min,
    Max,
    Count
};

static String8 strings[] = {
    String8Raw("Add"),
    String8Raw("Subtract"),
    String8Raw("ReverseSubtract"),
    String8Raw("Min"),
    String8Raw("Max"),
    String8Raw("Count"),
};

static String8 String(Enum value) {
    return (value < Enum::Count ? strings[(int)value] : String8Raw("Unsupported"));
}
} // namespace BlendOp

struct BlendState
{
    BlendFactor::Enum src_color_blend_factor;
    BlendFactor::Enum dst_color_blend_factor;
    BlendOp::Enum     color_blend_op;

    BlendFactor::Enum src_alpha_blend_factor;
    BlendFactor::Enum dst_alpha_blend_factor;
    BlendOp::Enum     alpha_blend_op;
};

namespace ShaderUniformScope {
enum Enum
{
    Global,
    Instance,
    Local,
    Count
};

static const char* Strings[] = {
    "Global",
    "Instance",
    "Local",
    "Count",
};

static const char* String(Enum Value) {
    return (Value < Enum::Count ? Strings[(int)Value] : "Unsupported");
}
}; // namespace ShaderUniformScope

namespace Format {
enum Enum
{
    // Color Formats
    R8_UNORM,
    R32_SFLOAT,
    RGBA8_UNORM,
    RGB8_UNORM,
    BGRA8_UNORM,
    BGR8_UNORM,
    // Depth-Stencil Formats
    D16_UNORM,
    D32_SFLOAT,
    D16_UNORM_S8_UINT,
    D24_UNORM_S8_UINT,
    D32_SFLOAT_S8_UINT,
    Count
};

static const char* Strings[] = {
    "R8_UNORM",
    "R32_SFLOAT",
    "RGBA8_UNORM",
    "RGB8_UNORM",
    "BGRA8_UNORM",
    "BGR8_UNORM",
    "D16_UNORM",
    "D32_SFLOAT",
    "D16_UNORM_S8_UINT",
    "D24_UNORM_S8_UINT",
    "D32_SFLOAT_S8_UINT",
    "Count",
};

static const char* String(Enum Value) {
    return (Value < Enum::Count ? Strings[(int)Value] : "Unsupported");
}

// Returns how many bytes one pixel takes in the pixels WriteTexture and ReadTextureData work with
// For a format with stencil, that's the depth part alone
static u32 PixelSize(Enum format) {
    switch (format) {
        case R8_UNORM:             return 1;
        case D16_UNORM:
        case D16_UNORM_S8_UINT:    return 2;
        case RGB8_UNORM:
        case BGR8_UNORM:           return 3;
        case R32_SFLOAT:
        case RGBA8_UNORM:
        case BGRA8_UNORM:
        case D32_SFLOAT:
        case D24_UNORM_S8_UINT:
        case D32_SFLOAT_S8_UINT:   return 4;
        case Count:                return 0;
    }
}
}; // namespace Format

namespace TextureTiling {
enum Enum
{
    Optimal,
    Linear,
    Count
};

static const char* Strings[] = {
    "Optimal",
    "Linear",
    "Count",
};

static const char* String(Enum Value) {
    return (Value < Enum::Count ? Strings[(int)Value] : "Unsupported");
}
}; // namespace TextureTiling

namespace TextureSwizzle {
enum Enum
{
    // Keeps the channel as it is
    Identity,
    Zero,
    One,
    R,
    G,
    B,
    A,
    Count,
};

static const char* Strings[] = {
    "Identity",
    "Zero",
    "One",
    "R",
    "G",
    "B",
    "A",
    "Count",
};

static const char* String(Enum Value) {
    return (Value < Enum::Count ? Strings[(int)Value] : "Unsupported");
}
}; // namespace TextureSwizzle

namespace TextureType {
enum Enum
{
    Type1D,
    Type2D,
    Type3D,
    Count
};

static const char* Strings[] = {
    "Type1D",
    "Type2D",
    "Type3D",
    "Count",
};

static const char* String(Enum Value) {
    return (Value < Enum::Count ? Strings[(int)Value] : "Unsupported");
}
}; // namespace TextureType

namespace TextureFilter {
enum Enum
{
    Nearest,
    Linear,
    Count
};

static const char* Strings[] = {
    "Nearest",
    "Linear",
    "Count",
};

static const char* String(Enum Value) {
    return (Value < Enum::Count ? Strings[(int)Value] : "Unsupported");
}
}; // namespace TextureFilter

namespace TextureWrapMode {
enum Enum
{
    Repeat,
    MirroredRepeat,
    ClampToEdge,
    ClampToBorder,
    Count
};

static const char* Strings[] = {
    "Repeat",
    "MirroredRepeat",
    "ClampToEdge",
    "ClampToBorder",
    "Count",
};

static const char* String(Enum Value) {
    return (Value < Enum::Count ? Strings[(int)Value] : "Unsupported");
}
}; // namespace TextureWrapMode

namespace TextureMipMapMode {
enum Enum
{
    Nearest,
    Linear,
    Count
};

static const char* Strings[] = {
    "Nearest",
    "Linear",
    "Count",
};

static const char* String(Enum Value) {
    return (Value < Enum::Count ? Strings[(int)Value] : "Unsupported");
}
}; // namespace TextureMipMapMode

namespace SharingMode {
enum Enum
{
    Exclusive,
    Concurrent,
    Count
};

static const char* Strings[] = {
    "Exclusive",
    "Concurrent",
    "Count",
};

static const char* String(Enum Value) {
    return (Value < Enum::Count ? Strings[(int)Value] : "Unsupported");
}
} // namespace SharingMode

namespace CullModeFlags {
enum Enum
{
    None,
    Front,
    Back,
    FrontAndBack = Front | Back,
    Count,
};

static const char* Strings[] = {
    "None",
    "Front",
    "Back",
    "BackAndFront",
    "Count",
};

static const char* String(Enum Value) {
    return (Value < Enum::Count ? Strings[(int)Value] : "Unsupported");
}
} // namespace CullModeFlags

enum TextureUsageFlags
{
    TEXTURE_USAGE_FLAGS_TRANSFER_SRC = 1 << 0,
    TEXTURE_USAGE_FLAGS_TRANSFER_DST = 1 << 1,
    TEXTURE_USAGE_FLAGS_SAMPLED = 1 << 2,
    TEXTURE_USAGE_FLAGS_STORAGE = 1 << 3,
    TEXTURE_USAGE_FLAGS_COLOR_ATTACHMENT = 1 << 4,
    TEXTURE_USAGE_FLAGS_DEPTH_STENCIL_ATTACHMENT = 1 << 5,
    TEXTURE_USAGE_FLAGS_TRANSIENT_ATTACHMENT = 1 << 6,
};

enum TextureSampleCountFlags
{
    TEXTURE_SAMPLE_COUNT_FLAGS_1 = 1 << 0,
    TEXTURE_SAMPLE_COUNT_FLAGS_2 = 1 << 1,
    TEXTURE_SAMPLE_COUNT_FLAGS_4 = 1 << 2,
    TEXTURE_SAMPLE_COUNT_FLAGS_8 = 1 << 3,
    TEXTURE_SAMPLE_COUNT_FLAGS_16 = 1 << 4,
    TEXTURE_SAMPLE_COUNT_FLAGS_32 = 1 << 5,
    TEXTURE_SAMPLE_COUNT_FLAGS_64 = 1 << 6,
};

enum BufferUsageFlags
{
    BUFFER_USAGE_FLAGS_TRANSFER_SRC = 1 << 0,
    BUFFER_USAGE_FLAGS_TRANSFER_DST = 1 << 1,
    BUFFER_USAGE_FLAGS_UNIFORM_TEXEL_BUFFER = 1 << 2,
    BUFFER_USAGE_FLAGS_STORAGE_TEXEL_BUFFER = 1 << 3,
    BUFFER_USAGE_FLAGS_UNIFORM_BUFFER = 1 << 4,
    BUFFER_USAGE_FLAGS_STORAGE_BUFFER = 1 << 5,
    BUFFER_USAGE_FLAGS_INDEX_BUFFER = 1 << 6,
    BUFFER_USAGE_FLAGS_VERTEX_BUFFER = 1 << 7,
    BUFFER_USAGE_FLAGS_INDIRECT_BUFFER = 1 << 8,
    BUFFER_USAGE_FLAGS_SHADER_DEVICE_ADDRESS = 1 << 9,
};

enum MemoryPropertyFlags
{
    MEMORY_PROPERTY_FLAGS_DEVICE_LOCAL = 1 << 0,
    MEMORY_PROPERTY_FLAGS_HOST_VISIBLE = 1 << 1,
    MEMORY_PROPERTY_FLAGS_HOST_COHERENT = 1 << 2,
    // For buffers the CPU reads back: a 900x700 frame takes 1 ms with this and 250 ms without
    // Ignored if the GPU doesn't have this kind of memory
    MEMORY_PROPERTY_FLAGS_HOST_CACHED = 1 << 3,
};

// Same as defined in Vulkan
enum MemoryAllocateFlags
{
    MEMORY_ALLOCATE_DEVICE_ADDRESS = 0x00000002,
};

enum ShaderStageFlags : int
{
    SHADER_STAGE_FLAGS_VERTEX = 1 << 0,
    SHADER_STAGE_FLAGS_GEOMETRY = 1 << 1,
    SHADER_STAGE_FLAGS_FRAGMENT = 1 << 2,
    SHADER_STAGE_FLAGS_COMPUTE = 1 << 3,
    SHADER_STAGE_FLAGS_ALL = 1 << 4,
};

namespace LoadOp {
enum Enum
{
    Load,
    Clear,
    DontCare,
    Count
};

static const char* Strings[] = {
    "Load",
    "Clear",
    "DontCare",
};

static const char* String(Enum Value) {
    return (Value < Enum::Count ? Strings[(int)Value] : "Unsupported");
}
}; // namespace LoadOp

namespace StoreOp {
enum Enum
{
    Store,
    DontCare,
    Count
};
static const char* Strings[] = {"Store", "DontCare"};
static const char* String(Enum Value) {
    return (Value < Enum::Count ? Strings[(int)Value] : "Unsupported");
}
}; // namespace StoreOp

namespace TextureLayout {
enum Enum
{
    Undefined,
    RenderTarget,
    DepthStencil,
    PresentationTarget,
    Sampled,
    Count
};

static const char* Strings[] = {
    "Undefined",
    "RenderTarget",
    "DepthStencil",
    "PresentationTarget",
    "Sampled",
};

static const char* String(Enum Value) {
    return (Value < Enum::Count ? Strings[(int)Value] : "Unsupported");
}
}; // namespace TextureLayout

struct DepthTarget
{
    Handle<Texture>     texture;
    LoadOp::Enum        load_op = LoadOp::Clear;
    StoreOp::Enum       store_op = StoreOp::Store;
    LoadOp::Enum        stencil_load_op = LoadOp::Clear;
    StoreOp::Enum       stencil_store_op = StoreOp::Store;
    TextureLayout::Enum next_usage = TextureLayout::DepthStencil;
    f32                 depth = 1.0f;
    u32                 stencil = 0;
};

struct ColorTarget
{
    Handle<Texture>     texture;
    LoadOp::Enum        load_op = LoadOp::Clear;
    StoreOp::Enum       store_op = StoreOp::Store;
    TextureLayout::Enum next_usage = TextureLayout::RenderTarget;
    Vec4f               clear_color = {0.0f, 0.0f, 0.0f, 1.0f};
};

struct TextureSamplerDescription
{
    const char* debug_name = "";

    TextureFilter::Enum     min_filter = TextureFilter::Linear;
    TextureFilter::Enum     mag_filter = TextureFilter::Linear;
    TextureWrapMode::Enum   wrap_mode_u = TextureWrapMode::Repeat;
    TextureWrapMode::Enum   wrap_mode_v = TextureWrapMode::Repeat;
    TextureWrapMode::Enum   wrap_mode_w = TextureWrapMode::Repeat;
    TextureMipMapMode::Enum mip_map_mode = TextureMipMapMode::Linear;
    CompareOp::Enum         compare = CompareOp::Never;
    bool                    anisotropy_enabled = true;
};

struct TextureDescription
{
    const char* debug_name = "";

    Vec4f                   dimensions;
    Format::Enum            format;
    // TextureUsageFlags
    u64                     usage;
    TextureTiling::Enum     tiling = TextureTiling::Optimal;
    TextureType::Enum       type = TextureType::Type2D;
    TextureSampleCountFlags sample_count = TEXTURE_SAMPLE_COUNT_FLAGS_1;
    u32                     mip_levels = 1;
    SharingMode::Enum       sharing_mode = SharingMode::Exclusive;
    TextureSwizzle::Enum    swizzle[4] = {};
};

struct BufferDescription
{
    const char* DebugName;

    u64               Size;
    u64               UsageFlags;
    u64               MemoryPropertyFlags;
    u64               MemoryAllocationFlags;
    SharingMode::Enum SharingMode = SharingMode::Exclusive;
    bool              BindMemory = true;
    bool              MapMemory = false;
};

struct Buffer
{
    u64   size = 0;
    void* ptr = nullptr;

    // TODO (amn): Figure out what other fields we need here
};

struct BufferView
{
    Handle<Buffer> GPUBuffer = {};
    u8*            Ptr = 0; // Location of data inside the GPUBuffer
    u64            Offset = 0; // Offset from the start of the buffer
};

struct RenderPassSubpass
{
    bool      depth_target = false;
    Array<u8> color_target_slots;
};

struct RenderPassLayout
{
    Array<RenderPassSubpass> subpasses;
};

struct RenderPassDescription
{
    const char* debug_name;

    Vec4f              dimensions;
    Array<ColorTarget> color_targets;
    DepthTarget        depth_target;
    RenderPassLayout   layout;
};

struct RenderPass
{
    Vec4f              dimensions;
    DepthTarget        depth_target;
    Array<ColorTarget> color_targets;
};

enum CommandPoolCreateFlags : i32
{
    COMMAND_POOL_CREATE_FLAGS_TRANSIENT_BIT = 0x00000001,
    COMMAND_POOL_CREATE_FLAGS_RESET_COMMAND_BUFFER_BIT = 0x00000002,
    COMMAND_POOL_CREATE_FLAGS_PROTECTED_BIT = 0x00000004,
};

struct CommandPool
{
};

struct CommandPoolDescription
{
    const char* DebugName;

    u32                    QueueFamilyIndex;
    CommandPoolCreateFlags Flags;
};

struct CommandBuffer
{
    /// The GPU command pool this CmdBuffer was allocated from
    Handle<CommandPool> Pool;
};

struct CommandBufferDescription
{
    const char* DebugName;

    /// The GPU command pool to allocate this CmdBuffer from
    Handle<CommandPool> CommandPool;

    /// false if the buffer is supposed to be a secondary command buffer
    bool Primary = true;

    /// true if you want to begin the buffer right away
    bool Begin = false;

    /// Is this a single-use command buffer?
    /// Only valid if `CommandBufferDescription.Begin` is true
    bool SingleUse = false;

    /// Only valid if `CommandBufferDescription.Begin` is true
    bool RenderPassContinue = false;

    /// Only valid if `CommandBufferDescription.Begin` is true
    bool SimultaneousUse = false;
};

struct UploadBufferDescription
{
    Handle<Buffer> dst_buffer;
    Handle<Buffer> src_buffer;
    u64            size;
    u64            dst_offset = 0;
    u64            src_offset = 0;
};

struct ReadTextureDataDescription
{
    Handle<Texture>       SrcTexture = Handle<Texture>::Invalid();
    void*                 OutBuffer = nullptr;
    u32                   OutBufferSize = 0;
    Handle<CommandBuffer> CmdBuffer = Handle<CommandBuffer>::Invalid();
    i32                   OffsetX = 0;
    i32                   OffsetY = 0;
    u32                   Width = 0; // if 0, the entire image will be copied to the buffer
    u32                   Height = 0; // if 0, the entire image will be copied to the buffer
};

struct PhysicalDeviceFormatSpecs
{
    Format::Enum swapchain_format;
    Format::Enum depth_buffer_format;
};

struct GPUDevice
{
    u64  min_uniform_buffer_alignment;
    u64  min_storage_buffer_alignment;
    bool supports_device_local_host_visible;
};

struct RenderSurface
{
    ArenaAllocator* frame_arena;
    u16             draw_sequence;
    Draw*           draws = 0;
    u32             draw_count = 0;
    u32             max_draw_count = 0;
    bool            is_swapchain = false;

    String8 debug_name;
    // Shader variant to use when rendering to this surface
    String8 variant_name;
    u32     width;
    u32     height;

#if !KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    Handle<RenderPass> render_pass;
#endif

    Handle<Texture>        color_pass;
    Handle<Texture>        depth_pass;
    // Only the main surface has one, when MSAA is on
    Handle<Texture>        multisampled_color;
    // Sampler to use for sampling color and depth textures
    Handle<TextureSampler> texture_sampler;
    // From Begin's global_data; only valid until the end of the frame
    BufferView             global_data;

    // Mouse position relative to the surface
    // Used in global data
    vec2 relative_mouse_position;

    void Begin(ArenaAllocator* frame_arena, const GlobalShaderData& global_data);
    void Submit(const Renderable& renderable, u16 render_queue = RENDER_QUEUE_OPAQUE);
    void End();
};

struct BindGroupEntry
{
    union
    {
        Handle<Buffer>  buffer;
        Handle<Texture> texture;
    };

    Handle<TextureSampler> sampler;
    u32                    binding;
    ResourceType::Enum     type = ResourceType::StorageBuffer;
    // Slot in the binding's array
    u32                    array_index = 0;
    // The part of the buffer that shaders see, in bytes; a size of 0 goes to its end
    u64                    buffer_offset = 0;
    u64                    buffer_size = 0;
};

struct PipelineBinding
{
    u32                binding;
    ResourceType::Enum type;
    // Array size
    u32                count = 1;
    // ShaderStageFlags
    u64                stages = SHADER_STAGE_FLAGS_ALL;
};

struct PipelineSet
{
    const PipelineBinding* bindings;
    u32                    binding_count;
    // Set with GraphicsDevice::SetBindings instead of a bind group; needs VK_KHR_push_descriptor
    bool                   push_descriptors = false;
    // A single array that shaders index into, such as all the textures
    // Slots can be empty, or changed with UpdateBindGroup while the GPU uses the others
    bool                   bindless = false;
};

struct BindGroupDescription
{
    const char* debug_name;

    const BindGroupEntry* entries;
    u32                   entry_count;
    u32                   set_index;
    ShaderStageFlags      stage_flags = SHADER_STAGE_FLAGS_ALL;
    // Vulkan only, for a bindless set: the pipeline's own description of it, which has the size of the array
    // Null for other sets, which only have what's in `entries`
    const PipelineSet*    bindless_set = nullptr;
};

struct BindGroup
{
    // Required when binding
    u32 set_index;
};

struct PipelineShaderStage
{
    ShaderStageFlags stage;
    // SPIR-V for Vulkan, DXBC for Direct3D 11, a metallib for Metal
    const void*      code;
    u64              code_size;
    // Ignored on Direct3D 11, where the DXBC has only one function
    const char*      entry_point = "main";
};

struct PipelineVertexAttribute
{
    // location in GLSL, attribute(n) in Metal, ATTRIBUTEn in HLSL
    u32                  location;
    // In bytes
    u32                  offset;
    ShaderDataType::Enum format;
};

struct PipelineDescription
{
    const char*                debug_name;
    const PipelineShaderStage* stages;
    u32                        stage_count;

    // 0 if the vertex shader fetches its own vertices (vertex pulling), like the 3D shaders do
    u32                            vertex_stride;
    const PipelineVertexAttribute* vertex_attributes;
    u32                            vertex_attribute_count;

    PolygonMode::Enum   polygon_mode = PolygonMode::Fill;
    CullModeFlags::Enum cull_mode = CullModeFlags::None;
    // Vulkan only; lines stay 1 pixel wide if the GPU doesn't have wideLines
    f32                 line_width = 1.0f;

    // Vulkan only; CompareOp::Never turns depth testing off
    CompareOp::Enum depth_test = CompareOp::Never;
    bool            depth_write = false;
    bool            blend = false;
    BlendState      blend_state = {};

    // Format::Count means no attachment
    Format::Enum color_format = Format::Count;
    Format::Enum depth_format = Format::Count;
    // 1, 2, 4 or 8; more than 1 is Vulkan only
    u32          sample_count = 1;

    // Direct3D 11 and Metal only use one set, with the binding as the register or index
    const PipelineSet* sets;
    u32                set_count;
    // push_constant block in GLSL, register b0 in HLSL, buffer(1) in Metal
    u32                push_constant_size;
    u64                push_constant_stages = SHADER_STAGE_FLAGS_ALL;
};

struct Pipeline
{
    u32 set_count;
};

} // namespace r

struct Texture
{
    f32                        width;
    f32                        height;
    u8                         channels;
    r::Format::Enum            format;
    r::TextureSampleCountFlags sample_count;
    // TextureUsageFlags
    u64                        usage;

    char debug_name[255];
};

struct TextureSampler
{
    r::TextureSamplerDescription description;
};

} // namespace kraft

#pragma clang diagnostic pop