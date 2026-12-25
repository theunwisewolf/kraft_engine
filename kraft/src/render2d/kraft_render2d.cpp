#include <render2d/kraft_render2d.h>
#include <renderer/kraft_graphics_device.h>
#include <renderer/kraft_resource_manager.h>

namespace kraft::r2d {

using namespace kraft::math;

#define R_MAX_QUADS (1 << 16)
#define R_MAX_VERTS (R_MAX_QUADS * 6)
// A busy UI frame is about 4500 quads; the buffer grows if it needs more
#define R_INITIAL_QUADS (1 << 13)
#define R_MAX_BATCHES 4096
#define R_INITIAL_TEXTURES 256
#define R_MAX_CLIP_STACK 64
#define R_MAX_TRANSFORM_STACK 8
// In pixels; a frame is split into tiles to find which parts changed
#define R_TILE_SIZE 64
// Enough for a 16384x16384 frame
#define R_TILES_RESERVE ((u64)(16384 / R_TILE_SIZE) * (16384 / R_TILE_SIZE) + 1)

struct RVertex
{
    Vec2f pos;
    Vec2f uv;
    Vec4f color;
    Vec2f center;
    Vec2f half;
    Vec4f bcolor;
    // Top-left, top-right, bottom-right, bottom-left
    Vec4f radius;
    f32   softness;
    // Left, top, right, bottom
    Vec4f border;
    // Dash length and gap; zero for a solid border
    Vec2f dash;
};

struct RBatch
{
    u32                first_vertex;
    u32                vertex_count;
    r::Handle<Texture> texture;
    r::PixelRect       scissor;
    // Bounds of all its quads
    i32                left, top, right, bottom;
};

struct RTextureBinding
{
    // Pool slots get reused, so this is checked to catch a binding that was made for a destroyed texture
    r::Handle<Texture>      texture;
    r::Handle<r::BindGroup> bind_group;
    r::Handle<r::Pipeline>  pipeline;
    // Created by RendererCreateTexture, so shutdown destroys it
    bool                    owned;
    // The last draw that looked it up, so each draw does that only once
    u32                     draw_number;
};

struct RenderState
{
    r::GraphicsDevice* device;
    bool               overlay;
    bool               check_repaints;

    r::Handle<r::Pipeline>    pipeline;
    // Reads the red channel as alpha, for APIs without texture swizzles; otherwise the same as `pipeline`
    r::Handle<r::Pipeline>    coverage_pipeline;
    r::Handle<TextureSampler> sampler;
    RTextureBinding*          bindings;
    u32                       binding_capacity;
    r::Handle<Texture>        white_texture;
    // Goes up with every RDrawFrame
    u32                       draw_number;

    r::BufferView vertices;
    RVertex*      verts;
    u32           vertex_count;
    u32           vertex_capacity;
    // Vertices the last frame needed, including the ones it had to drop
    u32           vertex_wanted;
    b32           vertex_dropped;
    u32           width;
    u32           height;
    Vec4f         clear_color;

    RBatch batches[R_MAX_BATCHES];
    u32    batch_count;
    // Set until the 3D renderer calls RDrawOverlay at the end of its frame
    bool   overlay_pending;

    // One hash per tile; a tile is redrawn when its hash differs from the last frame's
    ArenaAllocator* tile_arena;
    u64*            tile_hashes;
    u64*            shown_tile_hashes;
    u8*             shown_changed;
    u8*             changed;
    u32             tile_columns;
    u32             tile_rows;
    // Set when a texture changed or the back buffers are new
    b32             repaint_all;
    u64             frames_shown;
    u64             frames_unchanged;
    Rect            clip_stack[R_MAX_CLIP_STACK];
    u32             clip_stack_count;
    RTransform      transform_stack[R_MAX_TRANSFORM_STACK];
    u32             transform_stack_count;
    bool            frame_active;

    FrameCapture capture;
};

static RenderState g_render;

//
// The quads' shaders and pipelines
//

// Built from shaders/quad.* by the app's build, which puts them in its --embed-dir folder
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
// clang-format off
#if defined(KRAFT_PLATFORM_WINDOWS)
static const u8 g_quad_vs_dxbc[] = {
#embed <shaders/quad_vs.dxbc>
};
static const u8 g_quad_ps_dxbc[] = {
#embed <shaders/quad_ps.dxbc>
};
static const u8 g_quad_coverage_ps_dxbc[] = {
#embed <shaders/quad_coverage_ps.dxbc>
};
#if !defined(KRAFT_NO_VULKAN)
// SPIR-V is read as u32, so it has to be 4-byte aligned
alignas(4) static const u8 g_quad_vert_spv[] = {
#embed <shaders/quad.vert.spv>
};
alignas(4) static const u8 g_quad_frag_spv[] = {
#embed <shaders/quad.frag.spv>
};
#endif
#else
static const u8 g_quad_metallib[] = {
#embed <shaders/quad.metallib>
};
#endif
// clang-format on
#pragma clang diagnostic pop

struct RQuadShaders
{
    r::PipelineShaderStage vertex;
    r::PipelineShaderStage fragment;
    // Only for APIs that can't swizzle textures
    r::PipelineShaderStage coverage_fragment;
};

static RQuadShaders RQuadShadersFor(RendererBackendType type) {
#if defined(KRAFT_PLATFORM_WINDOWS)
#if !defined(KRAFT_NO_VULKAN)
    if (type == RENDERER_BACKEND_TYPE_VULKAN) {
        return {
            .vertex = {.stage = r::SHADER_STAGE_FLAGS_VERTEX, .code = g_quad_vert_spv, .code_size = sizeof(g_quad_vert_spv)},
            .fragment = {.stage = r::SHADER_STAGE_FLAGS_FRAGMENT, .code = g_quad_frag_spv, .code_size = sizeof(g_quad_frag_spv)},
        };
    }
#endif

    (void)type;
    return {
        .vertex = {.stage = r::SHADER_STAGE_FLAGS_VERTEX, .code = g_quad_vs_dxbc, .code_size = sizeof(g_quad_vs_dxbc)},
        .fragment = {.stage = r::SHADER_STAGE_FLAGS_FRAGMENT, .code = g_quad_ps_dxbc, .code_size = sizeof(g_quad_ps_dxbc)},
        .coverage_fragment = {.stage = r::SHADER_STAGE_FLAGS_FRAGMENT, .code = g_quad_coverage_ps_dxbc, .code_size = sizeof(g_quad_coverage_ps_dxbc)},
    };
#else
    (void)type;
    return {
        .vertex = {.stage = r::SHADER_STAGE_FLAGS_VERTEX, .code = g_quad_metallib, .code_size = sizeof(g_quad_metallib), .entry_point = "quad_vertex"},
        .fragment = {.stage = r::SHADER_STAGE_FLAGS_FRAGMENT, .code = g_quad_metallib, .code_size = sizeof(g_quad_metallib), .entry_point = "quad_fragment"},
    };
#endif
}

static r::Handle<r::Pipeline> RCreateQuadPipeline(const char* debug_name, r::PipelineShaderStage vertex, r::PipelineShaderStage fragment) {
    r::PipelineBinding     texture_binding = {.binding = 0, .type = r::ResourceType::CombinedTextureSampler, .count = 1, .stages = r::SHADER_STAGE_FLAGS_FRAGMENT};
    r::PipelineSet         texture_set = {.bindings = &texture_binding, .binding_count = 1};
    r::PipelineShaderStage stages[2] = {vertex, fragment};

    r::PipelineVertexAttribute attributes[] = {
        {0, offsetof(RVertex, pos), r::ShaderDataType::Float2},
        {1, offsetof(RVertex, uv), r::ShaderDataType::Float2},
        {2, offsetof(RVertex, color), r::ShaderDataType::Float4},
        {3, offsetof(RVertex, center), r::ShaderDataType::Float2},
        {4, offsetof(RVertex, half), r::ShaderDataType::Float2},
        {5, offsetof(RVertex, bcolor), r::ShaderDataType::Float4},
        {6, offsetof(RVertex, radius), r::ShaderDataType::Float4},
        {7, offsetof(RVertex, softness), r::ShaderDataType::Float},
        {8, offsetof(RVertex, border), r::ShaderDataType::Float4},
        {9, offsetof(RVertex, dash), r::ShaderDataType::Float2},
    };

    // The push constant is the frame's size in pixels
    return r::ResourceManager->CreatePipeline({
        .debug_name = debug_name,
        .stages = stages,
        .stage_count = KRAFT_C_ARRAY_SIZE(stages),
        .vertex_stride = sizeof(RVertex),
        .vertex_attributes = attributes,
        .vertex_attribute_count = KRAFT_C_ARRAY_SIZE(attributes),
        .blend = true,
        .blend_state =
            {
                .src_color_blend_factor = r::BlendFactor::SrcAlpha,
                .dst_color_blend_factor = r::BlendFactor::OneMinusSrcAlpha,
                .color_blend_op = r::BlendOp::Add,
                .src_alpha_blend_factor = r::BlendFactor::One,
                .dst_alpha_blend_factor = r::BlendFactor::OneMinusSrcAlpha,
                .alpha_blend_op = r::BlendOp::Add,
            },
        .color_format = g_render.device->FrameFormat(),
        .sets = &texture_set,
        .set_count = 1,
        .push_constant_size = sizeof(Vec2f),
        .push_constant_stages = r::SHADER_STAGE_FLAGS_VERTEX,
    });
}

//
// Starting and stopping
//

static void RDrawOverlay();

bool RendererInit(Window* window, const RendererConfig* config) {
#if defined(KRAFT_PLATFORM_WINDOWS) && !defined(KRAFT_NO_VULKAN)
    r::GraphicsDevice* tried[2] = {&r::g_d3d11_graphics_device, &r::g_vulkan_graphics_device};
    if (config->backend == RENDERER_BACKEND_TYPE_VULKAN) {
        tried[0] = &r::g_vulkan_graphics_device;
        tried[1] = &r::g_d3d11_graphics_device;
    }
#elif defined(KRAFT_PLATFORM_WINDOWS)
    if (config->backend == RENDERER_BACKEND_TYPE_VULKAN) {
        KWARN("[render] Vulkan isn't built in (KRAFT_NO_VULKAN), so Direct3D 11 draws");
    }
    r::GraphicsDevice* tried[1] = {&r::g_d3d11_graphics_device};
#else
    if (config->backend == RENDERER_BACKEND_TYPE_VULKAN) {
        KWARN("[render] Vulkan is built for Windows only, so Metal draws");
    }
    r::GraphicsDevice* tried[1] = {&r::g_metal_graphics_device};
#endif

    if (config->overlay) {
        // Use the API the 3D renderer started
        for (r::GraphicsDevice* device : tried) {
            if (device->SetOverlay && device->SetOverlay(RDrawOverlay)) {
                g_render.device = device;
            }
        }

        if (!g_render.device) {
            KERROR("[render] There's no 3D renderer to draw over; it has to start before render2d, with Vulkan");
            return false;
        }
    }

    r::GraphicsDeviceDescription description = {
        .window = window,
        .gpu_preference = config->gpu_preference,
        .present_mode = config->present_mode,
        .enable_validation = config->enable_validation,
        .present_one_to_one = true,
        .allow_capture = config->allow_capture,
        .vulkan_driver_hint_path = config->vulkan_driver_hint_path,
        .texture_capacity = R_INITIAL_TEXTURES,
    };

    for (u32 index = 0; index < KRAFT_C_ARRAY_SIZE(tried) && !g_render.device; index++) {
        if (tried[index]->Init(&description)) {
            g_render.device = tried[index];
        } else if (index + 1 < KRAFT_C_ARRAY_SIZE(tried)) {
            KWARN("[render] %s could not start, trying %s", tried[index]->ApiTitle(), tried[index + 1]->ApiTitle());
        }
    }

    if (!g_render.device) {
        return false;
    }

    f64 pipeline_start = Platform::GetAbsoluteTime();
    g_render.overlay = config->overlay;
    g_render.check_repaints = config->check_repaints;

    g_render.sampler = r::ResourceManager->CreateTextureSampler({
        .debug_name = "Render2dSampler",
        .min_filter = r::TextureFilter::Linear,
        .mag_filter = r::TextureFilter::Linear,
        .wrap_mode_u = r::TextureWrapMode::ClampToEdge,
        .wrap_mode_v = r::TextureWrapMode::ClampToEdge,
        .wrap_mode_w = r::TextureWrapMode::ClampToEdge,
        .mip_map_mode = r::TextureMipMapMode::Linear,
        .anisotropy_enabled = false,
    });

    RQuadShaders shaders = RQuadShadersFor(g_render.device->type);
    g_render.pipeline = RCreateQuadPipeline("Render2dQuads", shaders.vertex, shaders.fragment);
    g_render.coverage_pipeline = g_render.pipeline;
    if (!g_render.device->swizzles_textures) {
        g_render.coverage_pipeline = RCreateQuadPipeline("Render2dCoverageQuads", shaders.vertex, shaders.coverage_fragment);
    }

    if (!g_render.pipeline || !g_render.coverage_pipeline) {
        RendererShutdown();
        return false;
    }

    g_render.vertex_capacity = R_INITIAL_QUADS * 6;
    u8 white[4] = {255, 255, 255, 255};
    g_render.white_texture = RendererCreateTexture(1, 1, white, sizeof(white));
    KINFO("[render] %s, pipelines made in %.1f ms", g_render.device->ApiTitle(), (Platform::GetAbsoluteTime() - pipeline_start) * 1000.0);
    return true;
}

void RendererShutdown() {
    KINFO("[render] %llu frames shown, %llu left as they were since nothing changed", (unsigned long long)g_render.frames_shown, (unsigned long long)g_render.frames_unchanged);
    if (g_render.tile_arena) {
        DestroyArena(g_render.tile_arena);
    }

    FrameCaptureFree(&g_render.capture);
    if (g_render.device) {
        // An overlay's device keeps running for the 3D renderer, so everything made here has to be destroyed here
        // Samplers can't be destroyed; they go away with the device
        for (u32 index = 0; index < g_render.binding_capacity; index++) {
            RTextureBinding* binding = &g_render.bindings[index];
            if (binding->bind_group) {
                r::ResourceManager->DestroyBindGroup(binding->bind_group);
            }

            if (binding->owned) {
                r::ResourceManager->DestroyTexture(binding->texture);
            }
        }

        if (g_render.coverage_pipeline != g_render.pipeline) {
            r::ResourceManager->DestroyPipeline(g_render.coverage_pipeline);
        }

        r::ResourceManager->DestroyPipeline(g_render.pipeline);
        if (g_render.overlay) {
            g_render.device->SetOverlay(nullptr);
        } else {
            g_render.device->Shutdown();
        }
    }

    if (g_render.bindings) {
        Free(g_render.bindings, sizeof(RTextureBinding) * g_render.binding_capacity, MEMORY_TAG_RENDERER);
    }

    g_render = {};
}

//
// Textures
//

// Finds a texture's bind group and pipeline, and creates the bind group on first use
// Returns null if the texture is invalid or destroyed
static RTextureBinding* RBindTexture(r::Handle<Texture> texture) {
    Texture* metadata = texture ? r::ResourceManager->GetTextureMetadata(texture) : nullptr;
    if (!metadata) {
        return nullptr;
    }

    u32 index = texture.GetIndex();
    if (index >= g_render.binding_capacity) {
        u32              capacity = Max(index + 1, Max(g_render.binding_capacity * 2, (u32)R_INITIAL_TEXTURES));
        RTextureBinding* bindings = (RTextureBinding*)Malloc(sizeof(RTextureBinding) * capacity, MEMORY_TAG_RENDERER);
        for (u32 i = 0; i < capacity; i++) {
            bindings[i] = i < g_render.binding_capacity ? g_render.bindings[i] : RTextureBinding{};
        }

        if (g_render.bindings) {
            Free(g_render.bindings, sizeof(RTextureBinding) * g_render.binding_capacity, MEMORY_TAG_RENDERER);
        }

        g_render.bindings = bindings;
        g_render.binding_capacity = capacity;
    }

    RTextureBinding* binding = &g_render.bindings[index];
    if (binding->texture == texture) {
        return binding;
    }

    if (binding->bind_group) {
        r::ResourceManager->DestroyBindGroup(binding->bind_group);
    }

    r::BindGroupEntry entry = {
        .texture = texture,
        .sampler = g_render.sampler,
        .binding = 0,
        .type = r::ResourceType::CombinedTextureSampler,
    };

    *binding = {
        .texture = texture,
        .bind_group = r::ResourceManager->CreateBindGroup({
            .debug_name = "Render2dTexture",
            .entries = &entry,
            .entry_count = 1,
            .set_index = 0,
            .stage_flags = r::SHADER_STAGE_FLAGS_FRAGMENT,
        }),
        .pipeline = metadata->format == r::Format::R8_UNORM ? g_render.coverage_pipeline : g_render.pipeline,
    };

    KASSERT(binding->bind_group);

    return binding;
}

r::Handle<Texture> RendererCreateTexture(u32 width, u32 height, const void* pixels, u64 size, r::Format::Enum format) {
    bool                  coverage = format == r::Format::R8_UNORM;
    r::TextureDescription description = {
        .debug_name = coverage ? "Render2dCoverage" : "Render2dImage",
        .dimensions = Vec4f((f32)width, (f32)height, 1.0f, coverage ? 1.0f : 4.0f),
        .format = format,
        .usage = r::TEXTURE_USAGE_FLAGS_TRANSFER_DST | r::TEXTURE_USAGE_FLAGS_SAMPLED,
    };

    if (coverage && g_render.device->swizzles_textures) {
        // Draws as white, with red as alpha
        description.swizzle[0] = r::TextureSwizzle::One;
        description.swizzle[1] = r::TextureSwizzle::One;
        description.swizzle[2] = r::TextureSwizzle::One;
        description.swizzle[3] = r::TextureSwizzle::R;
    }

    r::Handle<Texture> texture = r::ResourceManager->CreateTexture(description);
    if (!texture || !r::ResourceManager->WriteTexture(texture, pixels, size)) {
        KERROR("[render] A %ux%u texture couldn't be made", width, height);
        r::ResourceManager->DestroyTexture(texture);
        return r::Handle<Texture>::Invalid();
    }

    RBindTexture(texture)->owned = true;
    return texture;
}

bool RendererUpdateTexture(r::Handle<Texture> texture, const void* pixels, u64 size) {
    g_render.repaint_all = true;
    return r::ResourceManager->WriteTexture(texture, pixels, size);
}

void RendererDestroyTexture(r::Handle<Texture> texture) {
    RTextureBinding* binding = RBindTexture(texture);
    if (binding) {
        r::ResourceManager->DestroyBindGroup(binding->bind_group);
        r::ResourceManager->DestroyTexture(texture);
        *binding = {};
        g_render.repaint_all = true;
    }
}

r::Handle<Texture> RendererWhiteTexture() {
    return g_render.white_texture;
}

//
// Batches
//

static r::PixelRect ClipToScissor(Rect clip) {
    f32 width = (f32)g_render.width;
    f32 height = (f32)g_render.height;
    f32 min_x = Clamp(clip.min.x, 0.0f, width);
    f32 min_y = Clamp(clip.min.y, 0.0f, height);
    f32 max_x = Clamp(clip.max.x, 0.0f, width);
    f32 max_y = Clamp(clip.max.y, 0.0f, height);

    // Round outward, or a box with a fractional edge loses its last column of pixels, where the border is
    i32 left = (i32)floorf(min_x);
    i32 top = (i32)floorf(min_y);
    i32 right = (i32)ceilf(max_x);
    i32 bottom = (i32)ceilf(max_y);

    return r::PixelRect{left, top, Max(0, right - left), Max(0, bottom - top)};
}

static bool ScissorEq(r::PixelRect left, r::PixelRect right) {
    return left.x == right.x && left.y == right.y && left.width == right.width && left.height == right.height;
}

//
// Tiles, for finding what changed since the last frame
//

static u64 RHashMix(u64 hash, u64 value) {
    hash = (hash ^ value) * 0x9E3779B97F4A7C15ULL;
    return hash ^ (hash >> 31);
}

// Merges changed tiles into rects: runs within a row first, then identical runs in the rows below
// If there are more than KRAFT_GRAPHICS_MAX_FRAME_AREAS, returns one rect around all of them
static u32 RTileRects(u8* mask, r::PixelRect* out_rects) {
    u32 count = 0;
    b32 overflowed = false;
    i32 left = INT32_MAX;
    i32 top = INT32_MAX;
    i32 right = 0;
    i32 bottom = 0;
    for (u32 row = 0; row < g_render.tile_rows; row++) {
        u32 column = 0;
        while (column < g_render.tile_columns) {
            if (!mask[row * g_render.tile_columns + column]) {
                column++;
                continue;
            }

            u32 start = column;
            while (column < g_render.tile_columns && mask[row * g_render.tile_columns + column]) {
                column++;
            }

            i32 x = (i32)(start * R_TILE_SIZE);
            i32 y = (i32)(row * R_TILE_SIZE);
            i32 width = Min((i32)(column * R_TILE_SIZE), (i32)g_render.width) - x;
            i32 height = Min((i32)((row + 1) * R_TILE_SIZE), (i32)g_render.height) - y;
            left = Min(left, x);
            top = Min(top, y);
            right = Max(right, x + width);
            bottom = Max(bottom, y + height);
            b32 merged = false;
            for (u32 index = 0; index < count; index++) {
                r::PixelRect* rect = &out_rects[index];
                if (rect->x == x && rect->width == width && rect->y + rect->height == y) {
                    rect->height += height;
                    merged = true;
                    break;
                }
            }

            if (merged) {
                continue;
            }

            if (count < KRAFT_GRAPHICS_MAX_FRAME_AREAS) {
                out_rects[count++] = r::PixelRect{x, y, width, height};
            } else {
                overflowed = true;
            }
        }
    }

    if (overflowed) {
        out_rects[0] = r::PixelRect{left, top, right - left, bottom - top};
        return 1;
    }

    return count;
}

//
// Frames
//

void RendererWaitForFrame() {
    if (g_render.device && g_render.device->WaitForFrame) {
        g_render.device->WaitForFrame();
    }
}

bool RendererBeginFrame(Vec4f clear_color) {
    // Frames barely change from one to the next, so size this one by what the last one needed
    u32 capacity = g_render.vertex_capacity;
    if (g_render.vertex_wanted > capacity) {
        while (capacity < g_render.vertex_wanted && capacity < R_MAX_VERTS) {
            capacity *= 2;
        }

        if (capacity > R_MAX_VERTS) {
            capacity = R_MAX_VERTS;
        }

        KINFO("[render] vertex memory %u -> %u verts (%.1f MB)", g_render.vertex_capacity, capacity, (f64)(capacity * sizeof(RVertex)) / 1048576.0);
    }

    g_render.vertex_wanted = 0;
    g_render.overlay_pending = false;

    // The 3D renderer starts an overlay's frames
    r::GraphicsFrame frame = {};
    bool             started = g_render.overlay ? g_render.device->CurrentFrame(&frame) : g_render.device->BeginFrame(&frame);
    if (!started) {
        return false;
    }

    g_render.vertices = r::ResourceManager->AllocateFrameMemory(sizeof(RVertex) * capacity, 16, r::BUFFER_USAGE_FLAGS_VERTEX_BUFFER);
    KASSERT(g_render.vertices.Ptr);
    g_render.verts = (RVertex*)g_render.vertices.Ptr;
    g_render.vertex_capacity = g_render.verts ? capacity : 0;
    g_render.clear_color = clear_color;
    g_render.width = frame.width;
    g_render.height = frame.height;
    if (frame.fresh) {
        g_render.repaint_all = true;
    }

    // Reset the tile hashes; a new frame size repaints everything
    u32 columns = (g_render.width + R_TILE_SIZE - 1) / R_TILE_SIZE;
    u32 rows = (g_render.height + R_TILE_SIZE - 1) / R_TILE_SIZE;
    if (columns != g_render.tile_columns || rows != g_render.tile_rows) {
        u64 count = (u64)columns * rows + 1;
        u64 bytes = count * (2 * sizeof(u64) + 2) + 256;
        if (g_render.tile_arena) {
            ArenaClear(g_render.tile_arena);
            if (ArenaRoomLeft(g_render.tile_arena) < bytes) {
                DestroyArena(g_render.tile_arena);
                g_render.tile_arena = nullptr;
            }
        }

        if (!g_render.tile_arena) {
            g_render.tile_arena = CreateArenaFor(Max(bytes, R_TILES_RESERVE * (2 * sizeof(u64) + 2) + 256));
        }

        g_render.tile_hashes = ArenaPushArrayNoZero(g_render.tile_arena, u64, count);
        g_render.shown_tile_hashes = ArenaPushArray(g_render.tile_arena, u64, count);
        g_render.shown_changed = ArenaPushArray(g_render.tile_arena, u8, count);
        g_render.changed = ArenaPushArrayNoZero(g_render.tile_arena, u8, count);
        g_render.tile_columns = columns;
        g_render.tile_rows = rows;
        g_render.repaint_all = true;
    }

    // Tiles without quads show the clear color, so every hash starts from it
    u64 seed = 0xCBF29CE484222325ULL;
    for (u32 channel = 0; channel < 4; channel++) {
        u32 bits = 0;
        MemCpy(&bits, &((f32*)&clear_color)[channel], sizeof(bits));
        seed = RHashMix(seed, bits);
    }

    u64 count = (u64)columns * rows;
    for (u64 index = 0; index < count; index++) {
        g_render.tile_hashes[index] = seed;
    }

    g_render.vertex_count = 0;
    g_render.batch_count = 0;
    g_render.clip_stack_count = 0;
    g_render.clip_stack[g_render.clip_stack_count++] = RectXYWH(0, 0, (f32)frame.width, (f32)frame.height);
    g_render.transform_stack_count = 0;
    // Slot 0 is always the identity
    g_render.transform_stack[0] = RTransform{1.0f, Vec2f(0.0f, 0.0f)};
    g_render.frame_active = true;
    return true;
}

static Vec2f RotateAbout(Vec2f point, Vec2f center, f32 cosine, f32 sine) {
    f32 x = point.x - center.x;
    f32 y = point.y - center.y;

    return Vec2f(center.x + x * cosine - y * sine, center.y + x * sine + y * cosine);
}

static Rect RectTransformed(Rect rect, RTransform xform) {
    return RectMinMax(rect.min.x * xform.scale + xform.offset.x, rect.min.y * xform.scale + xform.offset.y, rect.max.x * xform.scale + xform.offset.x, rect.max.y * xform.scale + xform.offset.y);
}

static void PushQuadShaped(Rect dst, Rect shape, Rect uv, Vec4f color, r::Handle<Texture> tex, Vec4f bcolor, Vec4f radius, f32 softness, Vec4f border, f32 rotation, Vec2f dash) {
    if (!g_render.frame_active) {
        return;
    }

    RTransform xform = g_render.transform_stack[g_render.transform_stack_count];
    if (xform.scale != 1.0f) {
        dst = RectTransformed(dst, xform);
        shape = RectTransformed(shape, xform);
        // Scale these too, or a scaled box keeps full-size corners
        radius = Vec4f(radius.x * xform.scale, radius.y * xform.scale, radius.z * xform.scale, radius.w * xform.scale);
        border = Vec4f(border.x * xform.scale, border.y * xform.scale, border.z * xform.scale, border.w * xform.scale);
        dash = Vec2f(dash.x * xform.scale, dash.y * xform.scale);
        softness *= xform.scale;
    }

    // Skip quads that are fully clipped; each one could start a new batch, which adds up in a long scrolled list
    r::PixelRect scissor = ClipToScissor(g_render.clip_stack[g_render.clip_stack_count - 1]);
    f32          scissor_left = (f32)scissor.x;
    f32          scissor_top = (f32)scissor.y;
    if (dst.max.x <= scissor_left || dst.min.x >= scissor_left + (f32)scissor.width || dst.max.y <= scissor_top || dst.min.y >= scissor_top + (f32)scissor.height) {
        return;
    }

    g_render.vertex_wanted += 6;
    if (g_render.vertex_count + 6 > g_render.vertex_capacity) {
        g_render.vertex_dropped = true;
        return;
    }

    // Add to the last batch, or start a new one if the texture or scissor changes
    RBatch* batch = g_render.batch_count > 0 ? &g_render.batches[g_render.batch_count - 1] : nullptr;
    if (!batch || batch->texture != tex || !ScissorEq(batch->scissor, scissor)) {
        KASSERT(g_render.batch_count < R_MAX_BATCHES);
        batch = &g_render.batches[g_render.batch_count++];
        *batch = {
            .first_vertex = g_render.vertex_count,
            .texture = tex,
            .scissor = scissor,
            .left = INT32_MAX,
            .top = INT32_MAX,
            .right = INT32_MIN,
            .bottom = INT32_MIN,
        };
    }

    Vec2f top_left = dst.min;
    Vec2f bottom_right = dst.max;
    Vec2f top_right = Vec2f(bottom_right.x, top_left.y);
    Vec2f bottom_left = Vec2f(top_left.x, bottom_right.y);
    Vec2f uv_tl = uv.min;
    Vec2f uv_br = uv.max;
    Vec2f uv_tr = Vec2f(uv_br.x, uv_tl.y);
    Vec2f uv_bl = Vec2f(uv_tl.x, uv_br.y);
    Vec2f center = Vec2f((shape.min.x + shape.max.x) * 0.5f, (shape.min.y + shape.max.y) * 0.5f);
    Vec2f half = Vec2f((shape.max.x - shape.min.x) * 0.5f, (shape.max.y - shape.min.y) * 0.5f);
    f32   radius_limit = Min(half.x, half.y);
    radius = Vec4f(Min(radius.x, radius_limit), Min(radius.y, radius_limit), Min(radius.z, radius_limit), Min(radius.w, radius_limit));

    // Only the corners rotate; the shader can't do rounding or borders on a rotated quad, so only plain textured quads can be rotated
    if (rotation != 0.0f) {
        f32 cosine = cosf(rotation);
        f32 sine = sinf(rotation);
        top_left = RotateAbout(top_left, center, cosine, sine);
        top_right = RotateAbout(top_right, center, cosine, sine);
        bottom_right = RotateAbout(bottom_right, center, cosine, sine);
        bottom_left = RotateAbout(bottom_left, center, cosine, sine);
    }

    f32 reach_left = Min(Min(top_left.x, top_right.x), Min(bottom_right.x, bottom_left.x));
    f32 reach_top = Min(Min(top_left.y, top_right.y), Min(bottom_right.y, bottom_left.y));
    f32 reach_right = Max(Max(top_left.x, top_right.x), Max(bottom_right.x, bottom_left.x));
    f32 reach_bottom = Max(Max(top_left.y, top_right.y), Max(bottom_right.y, bottom_left.y));
    i32 left = Max((i32)floorf(reach_left), scissor.x);
    i32 top = Max((i32)floorf(reach_top), scissor.y);
    i32 right = Min((i32)ceilf(reach_right), scissor.x + scissor.width);
    i32 bottom = Min((i32)ceilf(reach_bottom), scissor.y + scissor.height);
    if (right > left && bottom > top) {
        f32 drawn[] = {
            top_left.x, top_left.y, bottom_right.x, bottom_right.y, uv_tl.x,  uv_tl.y,  uv_br.x,  uv_br.y,  color.x,  color.y,  color.z,  color.w,  center.x, center.y, half.x, half.y,
            bcolor.x,   bcolor.y,   bcolor.z,       bcolor.w,       radius.x, radius.y, radius.z, radius.w, softness, border.x, border.y, border.z, border.w, dash.x,   dash.y, rotation,
        };

        u64 quad_hash = RHashMix(0x84222325CBF29CE4ULL, ((u64)tex.GetGeneration() << 48) | ((u64)tex.GetIndex() << 32) | (u32)scissor.x);
        quad_hash = RHashMix(quad_hash, ((u64)(u32)scissor.y << 32) | (u32)scissor.width);
        quad_hash = RHashMix(quad_hash, (u32)scissor.height);
        for (u32 index = 0; index + 1 < KRAFT_C_ARRAY_SIZE(drawn); index += 2) {
            u64 pair = 0;
            MemCpy(&pair, &drawn[index], sizeof(pair));
            quad_hash = RHashMix(quad_hash, pair);
        }

        // Add the quad to the hash of every tile it touches
        i32 first_column = Max(left, 0) / R_TILE_SIZE;
        i32 first_row = Max(top, 0) / R_TILE_SIZE;
        i32 last_column = Min((right - 1) / R_TILE_SIZE, (i32)g_render.tile_columns - 1);
        i32 last_row = Min((bottom - 1) / R_TILE_SIZE, (i32)g_render.tile_rows - 1);
        for (i32 row = first_row; row <= last_row; row++) {
            u64* tiles = g_render.tile_hashes + (u64)row * g_render.tile_columns;
            for (i32 column = first_column; column <= last_column; column++) {
                tiles[column] = RHashMix(tiles[column], quad_hash);
            }
        }

        batch->left = Min(batch->left, left);
        batch->top = Min(batch->top, top);
        batch->right = Max(batch->right, right);
        batch->bottom = Max(batch->bottom, bottom);
    }

    RVertex* vertex = &g_render.verts[g_render.vertex_count];
    vertex[0] = {top_left, uv_tl, color, center, half, bcolor, radius, softness, border, dash};
    vertex[1] = {top_right, uv_tr, color, center, half, bcolor, radius, softness, border, dash};
    vertex[2] = {bottom_right, uv_br, color, center, half, bcolor, radius, softness, border, dash};
    vertex[3] = {top_left, uv_tl, color, center, half, bcolor, radius, softness, border, dash};
    vertex[4] = {bottom_right, uv_br, color, center, half, bcolor, radius, softness, border, dash};
    vertex[5] = {bottom_left, uv_bl, color, center, half, bcolor, radius, softness, border, dash};

    g_render.vertex_count += 6;
    batch->vertex_count += 6;
}

static void PushQuad(Rect dst, Rect uv, Vec4f color, r::Handle<Texture> tex, Vec4f bcolor, Vec4f radius, f32 softness, Vec4f border, f32 rotation = 0.0f) {
    PushQuadShaped(dst, dst, uv, color, tex, bcolor, radius, softness, border, rotation, Vec2f(0.0f, 0.0f));
}

void RendererPushShadow(Rect shape, Vec4f color, Vec4f radius, f32 blur) {
    Rect dst = RectMinMax(shape.min.x - blur, shape.min.y - blur, shape.max.x + blur, shape.max.y + blur);
    // The shader centers the fade on the edge, so doubling blur makes it reach `blur` pixels on each side
    PushQuadShaped(dst, shape, RectXYWH(0, 0, 1, 1), color, RendererWhiteTexture(), Vec4f(0, 0, 0, 0), radius, blur * 2.0f, Vec4f(0, 0, 0, 0), 0.0f, Vec2f(0.0f, 0.0f));
}

void RendererPushRectTextured(Rect dst, Rect uv, Vec4f color, r::Handle<Texture> tex) {
    PushQuad(dst, uv, color, tex, Vec4f(0, 0, 0, 0), Vec4f(0, 0, 0, 0), 0, Vec4f(0, 0, 0, 0));
}

void RendererPushRectTexturedRotated(Rect dst, Rect uv, Vec4f color, r::Handle<Texture> tex, f32 radians) {
    PushQuad(dst, uv, color, tex, Vec4f(0, 0, 0, 0), Vec4f(0, 0, 0, 0), 0, Vec4f(0, 0, 0, 0), radians);
}

void RendererPushRect(Rect dst, Vec4f color) {
    PushQuad(dst, RectXYWH(0, 0, 1, 1), color, RendererWhiteTexture(), Vec4f(0, 0, 0, 0), Vec4f(0, 0, 0, 0), 0, Vec4f(0, 0, 0, 0));
}

void RendererPushRectRounded(Rect dst, Vec4f fill, Vec4f border_color, Vec4f radius, Vec4f border, f32 softness) {
    PushQuad(dst, RectXYWH(0, 0, 1, 1), fill, RendererWhiteTexture(), border_color, radius, softness, border);
}

void RendererPushRectDashed(Rect dst, Vec4f fill, Vec4f border_color, Vec4f radius, Vec4f border, f32 softness, f32 dash, f32 gap) {
    PushQuadShaped(dst, dst, RectXYWH(0, 0, 1, 1), fill, RendererWhiteTexture(), border_color, radius, softness, border, 0.0f, Vec2f(dash, gap));
}

void RendererPushClip(Rect clip) {
    // Transform the clip now, since only the transforms active when it's pushed apply to it
    RTransform xform = g_render.transform_stack[g_render.transform_stack_count];
    if (xform.scale != 1.0f) {
        clip = RectMinMax(clip.min.x * xform.scale + xform.offset.x, clip.min.y * xform.scale + xform.offset.y, clip.max.x * xform.scale + xform.offset.x, clip.max.y * xform.scale + xform.offset.y);
    }

    Rect top = g_render.clip_stack[g_render.clip_stack_count - 1];
    KASSERT(g_render.clip_stack_count < R_MAX_CLIP_STACK);
    g_render.clip_stack[g_render.clip_stack_count++] = RectIntersect(clip, top);
}

void RendererPopClip() {
    if (g_render.clip_stack_count > 1) {
        g_render.clip_stack_count--;
    }
}

void RendererPushTransform(f32 scale, Vec2f pivot) {
    RTransform current = g_render.transform_stack[g_render.transform_stack_count];
    RTransform pushed = {scale, Vec2f(pivot.x * (1.0f - scale), pivot.y * (1.0f - scale))};
    // A submenu in a menu that's still opening scales with it
    RTransform composed = {pushed.scale * current.scale, Vec2f(pushed.offset.x * current.scale + current.offset.x, pushed.offset.y * current.scale + current.offset.y)};
    if (g_render.transform_stack_count + 1 < R_MAX_TRANSFORM_STACK) {
        g_render.transform_stack[++g_render.transform_stack_count] = composed;
    }
}

void RendererPopTransform() {
    if (g_render.transform_stack_count > 0) {
        g_render.transform_stack_count--;
    }
}

b32 RendererIsVsynced() {
    return g_render.device->IsVsynced();
}

const char* RendererGpuName() {
    return g_render.device->GpuName();
}

const char* RendererApiName() {
    return g_render.device->ApiName();
}

const char* RendererApiTitle() {
    return g_render.device->ApiTitle();
}

b32 RendererTakeDroppedGeometry() {
    b32 dropped = g_render.vertex_dropped;
    g_render.vertex_dropped = false;

    return dropped;
}

static r::PixelRect Intersect(r::PixelRect first, r::PixelRect second) {
    i32 left = Max(first.x, second.x);
    i32 top = Max(first.y, second.y);
    i32 right = Min(first.x + first.width, second.x + second.width);
    i32 bottom = Min(first.y + first.height, second.y + second.height);

    return r::PixelRect{left, top, Max(right - left, 0), Max(bottom - top, 0)};
}

// Clears and redraws only `areas`, or the whole frame when there are none
// clear_color: null keeps what's already there
static void RDrawFrame(const Vec4f* clear_color, const r::PixelRect* areas, u32 area_count) {
    r::GraphicsDevice* device = g_render.device;
    Vec2f              size = Vec2f((f32)g_render.width, (f32)g_render.height);
    g_render.draw_number++;
    device->BeginDrawing({.into_frame = true, .clear_color = clear_color, .areas = areas, .area_count = area_count});
    device->SetPipeline(g_render.pipeline);
    device->SetConstants(&size, sizeof(size));
    device->SetVertexBuffer(g_render.vertices);

    r::PixelRect           whole_frame = {0, 0, (i32)g_render.width, (i32)g_render.height};
    r::Handle<Texture>     bound_texture;
    r::Handle<r::Pipeline> bound_pipeline = g_render.pipeline;
    RTextureBinding*       binding = nullptr;
    r::PixelRect           bound_scissor = {};
    for (u32 area_index = 0; area_index < Max(area_count, 1u); area_index++) {
        r::PixelRect area = area_count > 0 ? areas[area_index] : whole_frame;
        for (u32 index = 0; index < g_render.batch_count; index++) {
            RBatch* batch = &g_render.batches[index];
            if (batch->vertex_count == 0 || batch->right <= area.x || batch->left >= area.x + area.width || batch->bottom <= area.y || batch->top >= area.y + area.height) {
                continue;
            }

            r::PixelRect scissor = Intersect(batch->scissor, area);
            if (scissor.width == 0 || scissor.height == 0) {
                continue;
            }

            if (!binding || batch->texture != bound_texture) {
                bound_texture = batch->texture;

                // A frame keeps switching between the same few textures, so look each one up only once
                // Safe because nothing is destroyed while drawing
                u32 texture_index = bound_texture.GetIndex();
                binding = texture_index < g_render.binding_capacity ? &g_render.bindings[texture_index] : nullptr;
                if (!binding || binding->texture != bound_texture || binding->draw_number != g_render.draw_number) {
                    binding = RBindTexture(bound_texture);
                }

                if (!binding) {
                    // The texture was destroyed or never valid
                    continue;
                }

                binding->draw_number = g_render.draw_number;
                if (binding->pipeline != bound_pipeline) {
                    device->SetPipeline(binding->pipeline);
                    bound_pipeline = binding->pipeline;
                }

                device->SetBindGroup(binding->bind_group);
            }

            if (!ScissorEq(scissor, bound_scissor)) {
                device->SetScissor(scissor);
                bound_scissor = scissor;
            }

            device->Draw(batch->vertex_count, batch->first_vertex);
        }
    }

    device->EndDrawing();
}

// Draws the frame's batches over the 3D renderer's frame; the GraphicsDevice calls it at the end of every frame
static void RDrawOverlay() {
    if (g_render.overlay_pending) {
        g_render.overlay_pending = false;
        RDrawFrame(nullptr, nullptr, 0);
    }
}

b32 RendererEndFrame() {
    g_render.frame_active = false;
    if (g_render.overlay) {
        // RDrawOverlay draws it when the 3D renderer ends its frame
        g_render.overlay_pending = true;
        g_render.frames_shown++;
        return true;
    }

    r::GraphicsDevice* device = g_render.device;
    FrameCapture*      capture = FrameCaptureWanted(&g_render.capture) ? &g_render.capture : nullptr;

    u64 tile_count = (u64)g_render.tile_columns * g_render.tile_rows;
    b32 all = g_render.repaint_all || !device->supports_partial_redraw;
    b32 any_changed = false;
    for (u64 index = 0; index < tile_count; index++) {
        g_render.changed[index] = g_render.tile_hashes[index] != g_render.shown_tile_hashes[index];
        any_changed = any_changed || g_render.changed[index];
    }

    if (!all && !any_changed && !capture) {
        device->AbandonFrame();
        g_render.frames_unchanged++;
        return false;
    }

    // The back buffer holds the frame from two frames ago, so redraw what changed in this frame and in the last one
    r::PixelRect changed[KRAFT_GRAPHICS_MAX_FRAME_AREAS];
    r::PixelRect repaint[KRAFT_GRAPHICS_MAX_FRAME_AREAS];
    u32          changed_count = 0;
    u32          repaint_count = 0;
    if (!all) {
        changed_count = RTileRects(g_render.changed, changed);
        for (u64 index = 0; index < tile_count; index++) {
            g_render.shown_changed[index] = g_render.shown_changed[index] || g_render.changed[index];
        }

        repaint_count = RTileRects(g_render.shown_changed, repaint);
    }

    if (all) {
        RDrawFrame(&g_render.clear_color, nullptr, 0);
    } else if (repaint_count > 0) {
        RDrawFrame(&g_render.clear_color, repaint, repaint_count);
        if (g_render.check_repaints) {
            // Draw the whole frame again, and log an error if it differs
            FrameCapture in_part = {};
            FrameCapture whole = {};
            g_render.device->ReadFrame(&in_part);
            RDrawFrame(&g_render.clear_color, nullptr, 0);
            g_render.device->ReadFrame(&whole);

            u32 differing = 0;
            i32 left = INT32_MAX, top = INT32_MAX, right = -1, bottom = -1;
            for (u32 row = 0; in_part.pixels && whole.pixels && row < whole.height; row++) {
                const u32* part_row = (const u32*)in_part.pixels + (u64)row * in_part.width;
                const u32* whole_row = (const u32*)whole.pixels + (u64)row * whole.width;
                for (u32 column = 0; column < whole.width; column++) {
                    if (part_row[column] != whole_row[column]) {
                        differing++;
                        left = Min(left, (i32)column);
                        top = Min(top, (i32)row);
                        right = Max(right, (i32)column);
                        bottom = Max(bottom, (i32)row);
                    }
                }
            }

            FrameCaptureFree(&in_part);
            FrameCaptureFree(&whole);
            if (differing > 0) {
                KERROR("[render] a frame drawn in part differs from it drawn whole at %u pixels, from %d,%d to %d,%d", differing, left, top, right, bottom);
            }
        }
    }

    b32 shown = device->EndFrame(capture, changed, changed_count);
    if (capture) {
        FrameCaptureDrawn(capture);
    }

    if (!shown) {
        g_render.frames_unchanged++;
        return false;
    }

    g_render.frames_shown++;
    u64* swap = g_render.shown_tile_hashes;
    g_render.shown_tile_hashes = g_render.tile_hashes;
    g_render.tile_hashes = swap;

    // The other back buffer needs a full redraw too
    for (u64 index = 0; index < tile_count; index++) {
        g_render.shown_changed[index] = all ? 1 : g_render.changed[index];
    }

    g_render.repaint_all = false;

    return true;
}

void RendererRepaintAll() {
    g_render.repaint_all = true;
}

void RendererCaptureNextFrame() {
    if (g_render.overlay) {
        KWARN("[render] An overlay can't capture frames, since they're the 3D renderer's; capture them with that renderer");
        return;
    }

    FrameCaptureAsk(&g_render.capture);
}

FrameCaptureStatus RendererTakeCapture(u8** out_pixels, u32* out_width, u32* out_height) {
    return FrameCaptureTake(&g_render.capture, out_pixels, out_width, out_height);
}

} // namespace kraft::r2d
