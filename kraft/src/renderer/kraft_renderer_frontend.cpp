#include "kraft_renderer_frontend.h"

#include "kraft_includes.h"

#include <kraft_types.h>
#include <renderer/kraft_graphics_device.h>

#include "radsort/radsort.h"

namespace kraft {
r::RendererFrontend* g_Renderer = nullptr;
r::GPUDevice*        g_Device = nullptr;
} // namespace kraft

namespace kraft::r {

static RendererFrameStats& CurrentFrameStats() {
    return g_Renderer->stats.current_frame;
}

static void BeginStatsFrame(RendererFrontend* renderer) {
#if 0
    if (renderer->stats.current_frame.frame_id != 0) {
        renderer->stats.last_completed_frame = renderer->stats.current_frame;

        // Periodic slug stats dump every 120 frames
        if (renderer->stats.current_frame.frame_id % 120 == 0) {
            const RendererSlugTextStats& s = renderer->stats.current_frame.slug_text;
            if (s.call_count > 0) {
                KINFO("=== SlugRenderText Stats (frame %llu) ===", renderer->stats.current_frame.frame_id);
                KINFO("  Calls: %u | Quads: %u | TextBytes: %llu", s.call_count, s.quad_count, s.text_byte_count);
                KINFO("  Total:          %.3f ms", s.total_ms);
                KINFO("  BuildGeometry:  %.3f ms (glyph_resolve: %.3f, kerning: %.3f, quad_build: %.3f)", s.build_geometry_ms, s.glyph_resolve_ms, s.kerning_ms, s.quad_build_ms);
                KINFO("  AllocDynGeo:    %.3f ms", s.allocate_dynamic_geometry_ms);
                KINFO("  VertexMemcpy:   %.3f ms (%llu bytes)", s.vertex_memcpy_ms, s.vertex_bytes_generated);
                KINFO("  IndexMemcpy:    %.3f ms (%llu bytes)", s.index_memcpy_ms, s.index_bytes_generated);
                KINFO("  MaterialUpdate: %.3f ms", s.material_update_ms);
                KINFO("=======================================");
            }

            const RendererSurfaceStats& surf = renderer->stats.current_frame.surfaces;
            KINFO("=== Surface Stats (frame %llu) ===", renderer->stats.current_frame.frame_id);
            KINFO(
                "  Begin: %.3f ms (%u) | Submit: %.3f ms (%u) | End: %.3f ms (%u)", surf.begin_total_ms, surf.begin_count, surf.submit_total_ms, surf.submit_count, surf.end_total_ms, surf.end_count
            );
            KINFO("  Sort: %.3f | GlobalProps: %.3f (%u)", surf.sort_ms, surf.global_properties_ms, surf.global_properties_count);
            KINFO("  PipelineSwitch: %.3f (%u) | CustomBindGroup: %.3f (%u)", surf.pipeline_switch_ms, surf.pipeline_bind_count, surf.custom_bind_group_ms, surf.custom_bind_group_bind_count);
            KINFO("  LocalProps: %.3f (%u) | DrawGeometry: %.3f (%u)", surf.local_properties_ms, surf.local_properties_count, surf.draw_geometry_ms, surf.draw_call_count);
            KINFO("  BeginSurface: %.3f | EndSurface: %.3f | ResetVariant: %.3f", surf.begin_surface_ms, surf.end_surface_ms, surf.reset_active_variant_ms);

            const RendererDynamicGeometryStats& dg = renderer->stats.current_frame.dynamic_geometry;
            KINFO("=== Dynamic Geometry Stats ===");
            KINFO("  AllocTotal: %.3f ms (%u allocs) | UploadTotal: %.3f ms", dg.allocation_total_ms, dg.allocation_count, dg.upload_total_ms);
            KINFO("  VertexRequested: %llu bytes | IndexRequested: %llu bytes", dg.vertex_bytes_requested, dg.index_bytes_requested);
            KINFO(
                "  VertexUpload: %.3f ms (%u calls, %u blocks, %u touched)", dg.vertex_upload.total_ms, dg.vertex_upload.call_count, dg.vertex_upload.block_count, dg.vertex_upload.touched_block_count
            );
            KINFO("  IndexUpload: %.3f ms (%u calls, %u blocks, %u touched)", dg.index_upload.total_ms, dg.index_upload.call_count, dg.index_upload.block_count, dg.index_upload.touched_block_count);
            KINFO("=======================================");
            fflush(stdout);
        }
    }
#endif

    renderer->stats.current_frame = {};
    renderer->stats.current_frame.frame_id = ++renderer->stats_frame_counter;
}

static const PipelineBinding g_frame_bindings[] = {
    // GlobalShaderData
    {.binding = 0, .type = ResourceType::UniformBuffer, .count = 1, .stages = SHADER_STAGE_FLAGS_ALL},
    {.binding = 1, .type = ResourceType::Sampler, .count = KRAFT_RENDERER_MAX_SAMPLERS, .stages = SHADER_STAGE_FLAGS_ALL},
    // Every material's properties
    {.binding = KRAFT_RENDERER_MATERIALS_BINDING, .type = ResourceType::StorageBuffer, .count = 1, .stages = SHADER_STAGE_FLAGS_ALL},
};

static const PipelineBinding g_textures_binding = {.binding = 0, .type = ResourceType::Texture, .count = KRAFT_RENDERER__MAX_GLOBAL_TEXTURES, .stages = SHADER_STAGE_FLAGS_FRAGMENT};

// Every shader has these, declared in its app's common.glsl; its own sets come after them
static const PipelineSet g_global_sets[] = {
    {.bindings = g_frame_bindings, .binding_count = KRAFT_C_ARRAY_SIZE(g_frame_bindings), .push_descriptors = true},
    // Unused
    {},
    {.bindings = &g_textures_binding, .binding_count = 1, .bindless = true},
};

// Global shader data and dynamic vertices ask for the same usage, so they share the same blocks of frame memory
static const u64 g_frame_data_usage = BUFFER_USAGE_FLAGS_STORAGE_BUFFER | BUFFER_USAGE_FLAGS_UNIFORM_BUFFER | BUFFER_USAGE_FLAGS_SHADER_DEVICE_ADDRESS;

struct RendererFrontendPrivate
{
    GraphicsDevice* device = nullptr;
    ArenaAllocator* arena;
    ArenaAllocator* frame_arena;
    // False when the last PrepareFrame had nothing to draw into; nothing can be recorded then
    bool            frame_started = false;

    // Its size and targets are the frame's
    RenderSurface main_surface;

    // For static geometry
    Handle<Buffer> vertex_buffer;
    Handle<Buffer> index_buffer;
    u32            current_vertex_buffer_offset;
    u32            current_index_buffer_offset;
    Handle<Buffer> materials_gpu_buffer;

    // Every texture, at its handle's index
    Handle<BindGroup> textures;

    FrameCapture capture;
} renderer_data_internal;

static const Vec4f g_clear_color = {0x1a / 255.0f, 0x1a / 255.0f, 0x1a / 255.0f, 1.0f};

static inline u64 MakeSortKey(u16 render_queue, u16 pipeline_id, u16 material_idx, u16 sequence) {
    return ((u64)render_queue << 48) | ((u64)pipeline_id << 32) | ((u64)material_idx << 16) | (u64)sequence;
}

void RendererFrontend::Init() {
    // Materials that don't choose a sampler use the one at index 0
    ResourceManager->CreateTextureSampler({});

    const u64 vertex_buffer_size = sizeof(Vertex3D) * 1024 * 1024;
    renderer_data_internal.vertex_buffer = ResourceManager->CreateBuffer({
        .DebugName = "GlobalVertexBuffer",
        .Size = vertex_buffer_size,
        .UsageFlags = BUFFER_USAGE_FLAGS_STORAGE_BUFFER | BUFFER_USAGE_FLAGS_TRANSFER_DST | BUFFER_USAGE_FLAGS_SHADER_DEVICE_ADDRESS,
        .MemoryPropertyFlags = MEMORY_PROPERTY_FLAGS_DEVICE_LOCAL,
    });

    const u64 index_buffer_size = sizeof(u32) * 1024 * 2048;
    renderer_data_internal.index_buffer = ResourceManager->CreateBuffer({
        .DebugName = "GlobalIndexBuffer",
        .Size = index_buffer_size,
        .UsageFlags = BUFFER_USAGE_FLAGS_TRANSFER_DST | BUFFER_USAGE_FLAGS_INDEX_BUFFER,
        .MemoryPropertyFlags = MEMORY_PROPERTY_FLAGS_DEVICE_LOCAL,
    });

    renderer_data_internal.current_vertex_buffer_offset = 0;
    renderer_data_internal.current_index_buffer_offset = 0;

    renderer_data_internal.materials_gpu_buffer = ResourceManager->CreateBuffer({
        .Size = this->settings->materials_buffer_size,
        .UsageFlags = BUFFER_USAGE_FLAGS_STORAGE_BUFFER | BUFFER_USAGE_FLAGS_TRANSFER_DST,
        .MemoryPropertyFlags = MEMORY_PROPERTY_FLAGS_DEVICE_LOCAL,
        .SharingMode = SharingMode::Exclusive,
    });

    renderer_data_internal.textures = ResourceManager->CreateBindGroup({
        .debug_name = "Textures",
        .set_index = 2,
        .bindless_set = &g_global_sets[2],
    });

    // Frame arena for per-frame allocations (draws, draw constants)
    renderer_data_internal.frame_arena = CreateArena({
        .ChunkSize = KRAFT_SIZE_MB(4),
        .Alignment = 16,
    });

    // Main swapchain surface
    renderer_data_internal.main_surface.is_swapchain = true;
}

bool RendererFrontend::PrepareFrame() {
    BeginStatsFrame(this);
    RendererFrameStats&        frame_stats = CurrentFrameStats();
    RendererPrepareFrameStats& prepare_stats = frame_stats.prepare_frame;
    KRAFT_TIMING_STATS_BEGIN(frame_timer);
    KRAFT_TIMING_STATS_BEGIN(prepare_timer);

    GraphicsFrame frame = {};
    {
        KRAFT_TIMING_STATS_BEGIN(begin_frame_timer);
        renderer_data_internal.frame_started = renderer_data_internal.device->BeginFrame(&frame);
        KRAFT_TIMING_STATS_ACCUM(begin_frame_timer, prepare_stats.begin_frame_ms);
    }

    if (!renderer_data_internal.frame_started) {
        KRAFT_TIMING_STATS_ACCUM(prepare_timer, prepare_stats.total_ms);
        KRAFT_TIMING_STATS_ACCUM2(frame_timer, frame_stats.total_ms, frame_stats.prepare_frame_ms);
        return false;
    }

    // Remake the main surface's targets when the frame's size changes
    RenderSurface& main_surface = renderer_data_internal.main_surface;
    if (frame.width != main_surface.width || frame.height != main_surface.height) {
        TextureSampleCountFlags sample_count = (TextureSampleCountFlags)this->settings->msaa_samples;
        main_surface.width = frame.width;
        main_surface.height = frame.height;

        ResourceManager->DestroyTexture(main_surface.depth_pass);
        main_surface.depth_pass = ResourceManager->CreateTexture({
            .debug_name = "MainDepth",
            .dimensions = {(f32)frame.width, (f32)frame.height, 1, 4},
            .format = g_Device->depth_format,
            .usage = TEXTURE_USAGE_FLAGS_DEPTH_STENCIL_ATTACHMENT,
            .sample_count = sample_count,
        });

        if (this->settings->msaa_samples > 1) {
            ResourceManager->DestroyTexture(main_surface.multisampled_color);
            main_surface.multisampled_color = ResourceManager->CreateTexture({
                .debug_name = "MainMultisampledColor",
                .dimensions = {(f32)frame.width, (f32)frame.height, 1, 4},
                .format = renderer_data_internal.device->FrameFormat(),
                .usage = TEXTURE_USAGE_FLAGS_COLOR_ATTACHMENT | TEXTURE_USAGE_FLAGS_TRANSIENT_ATTACHMENT,
                .sample_count = sample_count,
            });
        }
    }

    // Upload all the materials if any of them changed
    if (MaterialSystem::IsDirty()) {
        String8    materials = MaterialSystem::GetMaterialsBuffer();
        BufferView staging = ResourceManager->CreateTempBuffer(materials.count);

        prepare_stats.materials_uploaded = true;
        {
            KRAFT_TIMING_STATS_BEGIN(material_stage_memcpy_timer);
            MemCpy(staging.Ptr, materials.ptr, materials.count);
            KRAFT_TIMING_STATS_ACCUM(material_stage_memcpy_timer, prepare_stats.material_stage_memcpy_ms);
        }

        {
            KRAFT_TIMING_STATS_BEGIN(material_upload_timer);
            ResourceManager->UploadBuffer({
                .dst_buffer = renderer_data_internal.materials_gpu_buffer,
                .src_buffer = staging.GPUBuffer,
                .size = materials.count,
                .dst_offset = 0,
                .src_offset = staging.Offset,
            });
            KRAFT_TIMING_STATS_ACCUM(material_upload_timer, prepare_stats.material_upload_ms);
        }

        MaterialSystem::SetDirty(false);
    }

    // Put new textures in the slots their handles point to
    auto dirty_textures = TextureSystem::GetDirtyTextures();
    prepare_stats.dirty_texture_count = dirty_textures.Length;
    if (dirty_textures.Length > 0) {
        KRAFT_TIMING_STATS_BEGIN(texture_update_timer);
        for (u32 i = 0; i < dirty_textures.Length; i++) {
            KASSERT(dirty_textures[i].GetIndex() < KRAFT_RENDERER__MAX_GLOBAL_TEXTURES);
            BindGroupEntry entry = {.texture = dirty_textures[i], .binding = 0, .type = ResourceType::Texture, .array_index = dirty_textures[i].GetIndex()};
            ResourceManager->UpdateBindGroup(renderer_data_internal.textures, &entry, 1);
        }

        TextureSystem::ClearDirtyTextures();
        KRAFT_TIMING_STATS_ACCUM(texture_update_timer, prepare_stats.texture_update_ms);
    }

    KRAFT_TIMING_STATS_ACCUM(prepare_timer, prepare_stats.total_ms);
    KRAFT_TIMING_STATS_ACCUM2(frame_timer, frame_stats.total_ms, frame_stats.prepare_frame_ms);
    return true;
}

DynamicGeometryAllocation RendererFrontend::AllocateDynamicGeometry(u32 vertex_count, u32 vertex_stride, u32 index_count) {
    KASSERTM(this->stats_frame_counter > 0, "Did you forget to call Renderer.PrepareFrame()?");

    RendererDynamicGeometryStats& dynamic_stats = CurrentFrameStats().dynamic_geometry;
    KRAFT_TIMING_STATS_BEGIN(dynamic_alloc_timer);

    u32 vertex_size = vertex_count * vertex_stride;
    u32 index_size = index_count * sizeof(u32);

    u32 vertex_align = (u32)g_Device->min_storage_buffer_alignment;
    u32 index_align = sizeof(u32); // vkCmdBindIndexBuffer requires 4-byte alignment for UINT32

    // Vertices are read by address (vertex pulling), so they go in a storage buffer
    BufferView vertices = ResourceManager->AllocateFrameMemory(vertex_size, vertex_align, g_frame_data_usage);
    BufferView indices = ResourceManager->AllocateFrameMemory(index_size, index_align, BUFFER_USAGE_FLAGS_INDEX_BUFFER);

    dynamic_stats.allocation_count++;
    dynamic_stats.vertex_bytes_requested += vertex_size;
    dynamic_stats.index_bytes_requested += index_size;
    KRAFT_TIMING_STATS_ACCUM(dynamic_alloc_timer, dynamic_stats.allocation_total_ms);

    return {
        .vertex_buffer = vertices.GPUBuffer,
        .index_buffer = indices.GPUBuffer,
        .vertex_byte_offset = (u32)vertices.Offset,
        .index_byte_offset = (u32)indices.Offset,
        .vertex_ptr = vertices.Ptr,
        .index_ptr = indices.Ptr,
        .vertex_count = vertex_count,
        .index_count = index_count,
        .vertex_stride = vertex_stride,
    };
}

RenderSurface* RendererFrontend::GetMainSurface() {
    return &renderer_data_internal.main_surface;
}

void RendererFrontend::BeginMainRenderpass() {
    if (!renderer_data_internal.frame_started) {
        return;
    }

    RendererFrameStats& frame_stats = CurrentFrameStats();
    KRAFT_TIMING_STATS_BEGIN(begin_main_renderpass_timer);
    renderer_data_internal.device->BeginDrawing({
        .into_frame = true,
        .depth = renderer_data_internal.main_surface.depth_pass,
        .multisampled_color = renderer_data_internal.main_surface.multisampled_color,
        .clear_color = &g_clear_color,
        .flip_y = true,
    });
    KRAFT_TIMING_STATS_ACCUM2(begin_main_renderpass_timer, frame_stats.total_ms, frame_stats.begin_main_renderpass_ms);
}

void RendererFrontend::EndMainRenderpass() {
    if (!renderer_data_internal.frame_started) {
        return;
    }

    RendererFrameStats& frame_stats = CurrentFrameStats();
    KRAFT_TIMING_STATS_BEGIN(end_main_renderpass_timer);
    FrameCapture* capture = FrameCaptureWanted(&renderer_data_internal.capture) ? &renderer_data_internal.capture : nullptr;
    renderer_data_internal.device->EndDrawing();
    renderer_data_internal.device->EndFrame(capture, nullptr, 0);
    if (capture) {
        FrameCaptureDrawn(capture);
    }

    KRAFT_TIMING_STATS_ACCUM2(end_main_renderpass_timer, frame_stats.total_ms, frame_stats.end_main_renderpass_ms);
}

void RendererFrontend::CaptureNextFrame() {
    FrameCaptureAsk(&renderer_data_internal.capture);
}

FrameCaptureStatus RendererFrontend::TakeCapture(u8** out_pixels, u32* out_width, u32* out_height) {
    return FrameCaptureTake(&renderer_data_internal.capture, out_pixels, out_width, out_height);
}

//
// API
//

void RendererFrontend::CreateRenderPipeline(Shader* shader) {
    TempArena                     scratch = ScratchBegin(0, 0);
    const shaderfx::ShaderEffect& effect = shader->effect;

    // Collect the shader's bindings by set and number
    const shaderfx::ResourceBinding*            resources[KRAFT_RENDERER_MAX_SETS][KRAFT_RENDERER_MAX_BINDINGS_PER_SET] = {};
    const shaderfx::ResourceBindingsDefinition* blocks[] = {effect.global_resources, effect.local_resources};
    const u32                                   block_counts[] = {effect.global_resource_count, effect.local_resource_count};
    for (u32 i = 0; i < KRAFT_C_ARRAY_SIZE(blocks); i++) {
        for (u32 j = 0; j < block_counts[i]; j++) {
            for (u32 k = 0; k < blocks[i][j].binding_count; k++) {
                const shaderfx::ResourceBinding* resource = &blocks[i][j].bindings[k];
                KASSERT(resource->set < KRAFT_RENDERER_MAX_SETS && resource->binding < KRAFT_RENDERER_MAX_BINDINGS_PER_SET);
                resources[resource->set][resource->binding] = resource;
            }
        }
    }

    PipelineBinding bindings[KRAFT_RENDERER_MAX_SETS][KRAFT_RENDERER_MAX_BINDINGS_PER_SET];
    PipelineSet     sets[KRAFT_RENDERER_MAX_SETS] = {};
    u32             set_count = KRAFT_C_ARRAY_SIZE(g_global_sets);
    MemCpy(sets, g_global_sets, sizeof(g_global_sets));
    for (u32 set = KRAFT_C_ARRAY_SIZE(g_global_sets); set < KRAFT_RENDERER_MAX_SETS; set++) {
        sets[set].bindings = bindings[set];
        for (u32 i = 0; i < KRAFT_RENDERER_MAX_BINDINGS_PER_SET; i++) {
            if (const shaderfx::ResourceBinding* resource = resources[set][i]) {
                bindings[set][sets[set].binding_count++] = {.binding = resource->binding, .type = resource->type, .count = 1, .stages = (u64)resource->stage};
                set_count = set + 1;
            }
        }
    }

    shader->pipeline_count = effect.variant_count;
    shader->pipelines = (Handle<Pipeline>*)Malloc(sizeof(Handle<Pipeline>) * effect.variant_count, MEMORY_TAG_RENDERER, true);
    for (u32 i = 0; i < effect.variant_count; i++) {
        const shaderfx::VariantDefinition&     variant = effect.variants[i];
        const shaderfx::RenderStateDefinition* render_state = variant.render_state;

        PipelineShaderStage* stages = ArenaPushArray(scratch.arena, PipelineShaderStage, variant.shader_stage_count);
        for (u32 j = 0; j < variant.shader_stage_count; j++) {
            const shaderfx::VariantDefinition::ShaderDefinition& stage = variant.shader_stages[j];
            stages[j] = {.stage = stage.stage, .code = stage.code_fragment.code.ptr, .code_size = stage.code_fragment.code.count};
        }

        // The vertex shader reads vertices from a storage buffer, so there's no vertex input
        shader->pipelines[i] = ResourceManager->CreatePipeline({
            .debug_name = StringFormat(scratch.arena, "%S_%SPipeline", effect.name, variant.name).str,
            .stages = stages,
            .stage_count = variant.shader_stage_count,
            .polygon_mode = render_state->polygon_mode,
            .cull_mode = render_state->cull_mode,
            .line_width = render_state->line_width,
            .depth_test = render_state->z_test_op,
            .depth_write = render_state->z_write_enable,
            .blend = variant.has_color_output && render_state->blend_enable,
            .blend_state = render_state->blend_mode,
            .color_format = variant.has_color_output ? renderer_data_internal.device->FrameFormat() : Format::Count,
            .depth_format = variant.has_depth_output ? g_Device->depth_format : Format::Count,
            .sample_count = variant.msaa_samples > 0 ? (u32)variant.msaa_samples : (u32)this->settings->msaa_samples,
            .sets = sets,
            .set_count = set_count,
            .push_constant_size = 128,
            .push_constant_stages = SHADER_STAGE_FLAGS_ALL,
        });

        KASSERT(shader->pipelines[i]);
    }

    ScratchEnd(scratch);
}

void RendererFrontend::DestroyRenderPipeline(Shader* shader) {
    for (u32 i = 0; i < shader->pipeline_count; i++) {
        ResourceManager->DestroyPipeline(shader->pipelines[i]);
    }

    Free(shader->pipelines, sizeof(Handle<Pipeline>) * shader->pipeline_count, MEMORY_TAG_RENDERER);
    shader->pipelines = nullptr;
    shader->pipeline_count = 0;
}

void RendererFrontend::UseShader(const Shader* shader, u32 variant_index) {
    if (!renderer_data_internal.frame_started) {
        return;
    }

    renderer_data_internal.device->SetPipeline(shader->pipelines[variant_index]);
}

void RendererFrontend::DrawGeometry(const GeometryDrawData& draw_data, Handle<Buffer> index_buffer) {
    if (!renderer_data_internal.frame_started) {
        return;
    }

    renderer_data_internal.device->SetIndexBuffer({.GPUBuffer = index_buffer});
    renderer_data_internal.device->DrawIndexed(draw_data.IndexCount, draw_data.IndexBufferOffset / sizeof(u32));
}

void RendererFrontend::ApplyLocalShaderProperties(Shader* active_shader, void* data) {
    if (!renderer_data_internal.frame_started) {
        return;
    }

    renderer_data_internal.device->SetConstants(data, sizeof(DrawConstants));
}

static bool UploadToBuffer(Handle<Buffer> buffer, u32 offset, const void* data, u32 size) {
    if (!data || size == 0) {
        return true;
    }

    BufferView staging = ResourceManager->CreateTempBuffer(size);
    if (!staging.Ptr) {
        return false;
    }

    MemCpy(staging.Ptr, data, size);
    return ResourceManager->UploadBuffer({
        .dst_buffer = buffer,
        .src_buffer = staging.GPUBuffer,
        .size = size,
        .dst_offset = offset,
        .src_offset = staging.Offset,
    });
}

bool RendererFrontend::CreateGeometry(Geometry* geometry, u32 vertex_count, const void* vertices, u32 vertex_size, u32 index_count, const void* indices, const u32 index_size) {
    u32 vertex_buffer_offset = renderer_data_internal.current_vertex_buffer_offset;
    u32 index_buffer_offset = renderer_data_internal.current_index_buffer_offset;

    renderer_data_internal.current_vertex_buffer_offset += vertex_size * vertex_count;
    renderer_data_internal.current_index_buffer_offset += index_size * index_count;

    geometry->DrawData.IndexCount = index_count;
    geometry->DrawData.IndexBufferOffset = index_buffer_offset;
    geometry->DrawData.VertexByteOffset = vertex_buffer_offset;

    return UploadToBuffer(renderer_data_internal.vertex_buffer, vertex_buffer_offset, vertices, vertex_size * vertex_count) &&
           UploadToBuffer(renderer_data_internal.index_buffer, index_buffer_offset, indices, index_size * index_count);
}

bool RendererFrontend::UpdateGeometry(Geometry* geometry, u32 vertex_count, const void* vertices, u32 vertex_size, u32 index_count, const void* indices, const u32 index_size) {
    geometry->DrawData.IndexCount = index_count;

    // Re-upload to the same offsets
    return UploadToBuffer(renderer_data_internal.vertex_buffer, geometry->DrawData.VertexByteOffset, vertices, vertex_size * vertex_count) &&
           UploadToBuffer(renderer_data_internal.index_buffer, geometry->DrawData.IndexBufferOffset, indices, index_size * index_count);
}

#if !KRAFT_ENABLE_VK_DYNAMIC_RENDERING
static Handle<RenderPass> CreateSurfaceRenderPass(const RenderSurface* surface) {
    RenderPassDescription description = {
        .debug_name = surface->debug_name.str,
        .dimensions = {(f32)surface->width, (f32)surface->height, 0.0f, 0.0f},
    };

    RenderPassSubpass subpass = {.depth_target = (bool)surface->depth_pass};
    if (surface->color_pass) {
        subpass.color_target_slots = {0};
        description.color_targets = {{.texture = surface->color_pass, .next_usage = TextureLayout::Sampled}};
    }

    if (surface->depth_pass) {
        bool is_sampled = ResourceManager->GetTextureMetadata(surface->depth_pass)->usage & TEXTURE_USAGE_FLAGS_SAMPLED;
        description.depth_target = {.texture = surface->depth_pass, .next_usage = is_sampled ? TextureLayout::Sampled : TextureLayout::DepthStencil};
    }

    description.layout.subpasses = {subpass};
    return ResourceManager->CreateRenderPass(description);
}
#endif

RenderSurface RendererFrontend::CreateRenderSurface(String8 name, u32 width, u32 height, bool has_color, bool has_depth, bool depth_sample) {
    RenderSurface surface = {
        .debug_name = name,
        .variant_name = name,
        .width = width,
        .height = height,
    };

    if (has_color) {
        surface.color_pass = ResourceManager->CreateTexture({
            .debug_name = "ColorPassTexture",
            .dimensions = {(f32)width, (f32)height, 1, 4},
            .format = renderer_data_internal.device->FrameFormat(),
            .usage = TEXTURE_USAGE_FLAGS_COLOR_ATTACHMENT | TEXTURE_USAGE_FLAGS_SAMPLED,
        });
    }

    if (has_depth) {
        surface.depth_pass = ResourceManager->CreateTexture({
            .debug_name = "DepthPassTexture",
            .dimensions = {(f32)width, (f32)height, 1, 4},
            .format = g_Device->depth_format,
            .usage = (u64)TEXTURE_USAGE_FLAGS_DEPTH_STENCIL_ATTACHMENT | (depth_sample ? TEXTURE_USAGE_FLAGS_SAMPLED : 0),
        });
    }

    surface.texture_sampler = ResourceManager->CreateTextureSampler({
        .wrap_mode_u = TextureWrapMode::ClampToEdge,
        .wrap_mode_v = TextureWrapMode::ClampToEdge,
        .wrap_mode_w = TextureWrapMode::ClampToEdge,
        .compare = CompareOp::Never,
    });

#if !KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    surface.render_pass = CreateSurfaceRenderPass(&surface);
#endif

    return surface;
}

RenderSurface RendererFrontend::ResizeRenderSurface(RenderSurface& surface, u32 width, u32 height) {
    if (width == 0 || height == 0) {
        return surface;
    }

    KDEBUG("Viewport size set to = %d, %d", width, height);

    surface.width = width;
    surface.height = height;
    for (Handle<Texture>* target : {&surface.color_pass, &surface.depth_pass}) {
        // A shadow map has no color texture
        if (!*target) {
            continue;
        }

        Texture old = *ResourceManager->GetTextureMetadata(*target);
        ResourceManager->DestroyTexture(*target);
        *target = ResourceManager->CreateTexture({
            .debug_name = old.debug_name,
            .dimensions = {(f32)width, (f32)height, 1, (f32)old.channels},
            .format = old.format,
            .usage = old.usage,
            .sample_count = old.sample_count,
        });
    }

#if !KRAFT_ENABLE_VK_DYNAMIC_RENDERING
    ResourceManager->DestroyRenderPass(surface.render_pass);
    surface.render_pass = CreateSurfaceRenderPass(&surface);
#endif

    return surface;
}

const RendererStats& RendererFrontend::GetStats() const {
    return this->stats;
}

void RendererFrontend::RecordSlugTextStats(const RendererSlugTextStats& stats) {
    if (this->stats.current_frame.frame_id == 0) {
        return;
    }

    RendererFrameStats&    frame_stats = this->stats.current_frame;
    RendererSlugTextStats& slug_stats = frame_stats.slug_text;

    frame_stats.total_ms += stats.total_ms;
    slug_stats.total_ms += stats.total_ms;
    slug_stats.build_geometry_ms += stats.build_geometry_ms;
    slug_stats.glyph_resolve_ms += stats.glyph_resolve_ms;
    slug_stats.kerning_ms += stats.kerning_ms;
    slug_stats.quad_build_ms += stats.quad_build_ms;
    slug_stats.allocate_dynamic_geometry_ms += stats.allocate_dynamic_geometry_ms;
    slug_stats.vertex_memcpy_ms += stats.vertex_memcpy_ms;
    slug_stats.index_memcpy_ms += stats.index_memcpy_ms;
    slug_stats.material_update_ms += stats.material_update_ms;
    slug_stats.call_count += stats.call_count;
    slug_stats.quad_count += stats.quad_count;
    slug_stats.text_byte_count += stats.text_byte_count;
    slug_stats.vertex_bytes_generated += stats.vertex_bytes_generated;
    slug_stats.index_bytes_generated += stats.index_bytes_generated;
}

Geometry* RendererFrontend::CreatePlaneGeometry(f32 uv_scale) {
    Vertex3D vertices[4] = {
        {.Position = {-0.5f, 0.0f, -0.5f}, .UV = {0.0f, 0.0f}, .Normal = {0.0f, 1.0f, 0.0f}, .Tangent = {1.0f, 0.0f, 0.0f, 1.0f}},
        {.Position = {0.5f, 0.0f, -0.5f}, .UV = {uv_scale, 0.0f}, .Normal = {0.0f, 1.0f, 0.0f}, .Tangent = {1.0f, 0.0f, 0.0f, 1.0f}},
        {.Position = {0.5f, 0.0f, 0.5f}, .UV = {uv_scale, uv_scale}, .Normal = {0.0f, 1.0f, 0.0f}, .Tangent = {1.0f, 0.0f, 0.0f, 1.0f}},
        {.Position = {-0.5f, 0.0f, 0.5f}, .UV = {0.0f, uv_scale}, .Normal = {0.0f, 1.0f, 0.0f}, .Tangent = {1.0f, 0.0f, 0.0f, 1.0f}},
    };

    u32 indices[6] = {0, 2, 1, 0, 3, 2};

    return GeometrySystem::AcquireGeometryWithData({
        .VertexCount = 4,
        .IndexCount = 6,
        .VertexSize = sizeof(Vertex3D),
        .IndexSize = sizeof(u32),
        .Vertices = vertices,
        .Indices = indices,
    });
}

void RenderSurface::Begin(ArenaAllocator* frame_arena, const GlobalShaderData& global_data) {
    KASSERTM(g_Renderer->stats_frame_counter > 0, "Did you forget to call Renderer.PrepareFrame()?");
    RendererFrameStats&   frame_stats = CurrentFrameStats();
    RendererSurfaceStats& surface_stats = frame_stats.surfaces;
    surface_stats.begin_count++;
    KRAFT_TIMING_STATS_BEGIN(surface_begin_timer);

    this->frame_arena = frame_arena;
    this->max_draw_count = 8192;
    this->draws = ArenaPushArray(this->frame_arena, Draw, this->max_draw_count);
    this->draw_count = 0;
    this->draw_sequence = 0;

    {
        KRAFT_TIMING_STATS_BEGIN(global_ubo_copy_timer);
        this->global_data = ResourceManager->AllocateFrameMemory(sizeof(global_data), g_Device->min_uniform_buffer_alignment, g_frame_data_usage);
        MemCpy(this->global_data.Ptr, &global_data, sizeof(global_data));
        KRAFT_TIMING_STATS_ACCUM(global_ubo_copy_timer, surface_stats.global_ubo_copy_ms);
    }

    // Set the active shader variant for this surface
    {
        KRAFT_TIMING_STATS_BEGIN(set_active_variant_timer);
        ShaderSystem::SetActiveVariant(this->variant_name);
        KRAFT_TIMING_STATS_ACCUM(set_active_variant_timer, surface_stats.set_active_variant_ms);
    }

    KRAFT_TIMING_STATS_ACCUM2(surface_begin_timer, frame_stats.total_ms, surface_stats.begin_total_ms);
}

void RenderSurface::Submit(const Renderable& renderable, u16 render_queue) {
    RendererFrameStats&   frame_stats = CurrentFrameStats();
    RendererSurfaceStats& surface_stats = frame_stats.surfaces;
    surface_stats.submit_count++;
    KRAFT_TIMING_STATS_BEGIN(surface_submit_timer);

    KASSERTM(this->draw_count < this->max_draw_count, "Draw array overflow! Increase max_draw_count.");

    Handle<Buffer> vertex_buffer = renderable.VertexBuffer ? renderable.VertexBuffer : renderer_data_internal.vertex_buffer;
    Handle<Buffer> index_buffer = renderable.IndexBuffer ? renderable.IndexBuffer : renderer_data_internal.index_buffer;

    DrawConstants* constants = ArenaPush(this->frame_arena, DrawConstants);
    constants->model = renderable.ModelMatrix;
    constants->entity_id = renderable.EntityId;
    constants->material_idx = renderable.MaterialInstance->buffer_index;
    constants->mouse_position = this->relative_mouse_position;
    constants->vertex_address = ResourceManager->GetBufferDeviceAddress(vertex_buffer) + renderable.DrawData.VertexByteOffset;

    u16 pipeline_id = renderable.MaterialInstance->shader->id;
    u64 sort_key = MakeSortKey(render_queue, pipeline_id, renderable.MaterialInstance->id, this->draw_sequence++);
    this->draws[this->draw_count++] = Draw{
        .sort_key = sort_key,
        .index_buffer = index_buffer,
        .draw_constants = constants,
        .custom_bind_group = renderable.CustomBindGroup,
        .index_offset = renderable.DrawData.IndexBufferOffset,
        .index_count = renderable.DrawData.IndexCount,
        .pipeline_id = pipeline_id,
    };

    KRAFT_TIMING_STATS_ACCUM2(surface_submit_timer, frame_stats.total_ms, surface_stats.submit_total_ms);
}

RSFORCEINLINE int draw_less_than(void* element_a, void* element_b) {
    return (*(Draw*)element_a).sort_key < (*(Draw*)element_b).sort_key;
}

void RenderSurface::End() {
    if (!renderer_data_internal.frame_started) {
        ShaderSystem::SetActiveVariant({});
        return;
    }

    RendererFrameStats&   frame_stats = CurrentFrameStats();
    RendererSurfaceStats& surface_stats = frame_stats.surfaces;
    surface_stats.end_count++;
    KRAFT_TIMING_STATS_BEGIN(surface_end_timer);

    if (!this->is_swapchain) {
        KRAFT_TIMING_STATS_BEGIN(begin_surface_timer);
        // Not flipped like the main pass, so it comes out upside down; the shaders that sample shadow maps count on it
        renderer_data_internal.device->BeginDrawing({
            .color = this->color_pass,
            .depth = this->depth_pass,
            .clear_color = &g_clear_color,
#if !KRAFT_ENABLE_VK_DYNAMIC_RENDERING
            .render_pass = this->render_pass,
#endif
        });
        KRAFT_TIMING_STATS_ACCUM(begin_surface_timer, surface_stats.begin_surface_ms);
    }

    GraphicsDevice*   device = renderer_data_internal.device;
    u16               last_pipeline_id = UINT16_MAX;
    Handle<BindGroup> last_bind_group;
    Handle<Buffer>    last_index_buffer;
    Shader*           current_shader = nullptr;
    bool              global_properties_applied = false;

    if (this->draw_count > 0) {
        KRAFT_TIMING_STATS_BEGIN(sort_timer);
        radsort(this->draws, this->draw_count, draw_less_than);
        KRAFT_TIMING_STATS_ACCUM(sort_timer, surface_stats.sort_ms);
    }

    for (u32 i = 0; i < this->draw_count; i++) {
        Draw& draw = this->draws[i];

        if (draw.pipeline_id != last_pipeline_id) {
            {
                KRAFT_TIMING_STATS_BEGIN(pipeline_switch_timer);
                current_shader = ShaderSystem::BindByID(draw.pipeline_id);
                KRAFT_TIMING_STATS_ACCUM(pipeline_switch_timer, surface_stats.pipeline_switch_ms);
            }
            surface_stats.pipeline_bind_count++;
            last_pipeline_id = draw.pipeline_id;
            last_bind_group = Handle<BindGroup>();
        }

        // The shader doesn't have the surface's variant
        if (!current_shader) {
            continue;
        }

        // Every shader has the same global sets, so they stay bound when the pipeline changes
        if (!global_properties_applied) {
            KRAFT_TIMING_STATS_BEGIN(global_properties_timer);
            Handle<TextureSampler> samplers[KRAFT_RENDERER_MAX_SAMPLERS];
            u32                    sampler_count = ResourceManager->GetTextureSamplers(samplers, KRAFT_RENDERER_MAX_SAMPLERS);
            BindGroupEntry         entries[2 + KRAFT_RENDERER_MAX_SAMPLERS] = {
                {.buffer = this->global_data.GPUBuffer, .binding = 0, .type = ResourceType::UniformBuffer, .buffer_offset = this->global_data.Offset, .buffer_size = sizeof(GlobalShaderData)},
                {.buffer = renderer_data_internal.materials_gpu_buffer, .binding = KRAFT_RENDERER_MATERIALS_BINDING, .type = ResourceType::StorageBuffer},
            };

            for (u32 j = 0; j < sampler_count; j++) {
                entries[2 + j] = {.sampler = samplers[j], .binding = 1, .type = ResourceType::Sampler, .array_index = j};
            }

            device->SetBindings(0, entries, 2 + sampler_count);
            device->SetBindGroup(renderer_data_internal.textures);
            KRAFT_TIMING_STATS_ACCUM(global_properties_timer, surface_stats.global_properties_ms);
            surface_stats.global_properties_count++;
            global_properties_applied = true;
        }

        if (draw.custom_bind_group && draw.custom_bind_group != last_bind_group) {
            {
                KRAFT_TIMING_STATS_BEGIN(custom_bind_group_timer);
                device->SetBindGroup(draw.custom_bind_group);
                KRAFT_TIMING_STATS_ACCUM(custom_bind_group_timer, surface_stats.custom_bind_group_ms);
            }
            surface_stats.custom_bind_group_bind_count++;
            last_bind_group = draw.custom_bind_group;
        }

        {
            KRAFT_TIMING_STATS_BEGIN(local_properties_timer);
            device->SetConstants(draw.draw_constants, sizeof(DrawConstants));
            KRAFT_TIMING_STATS_ACCUM(local_properties_timer, surface_stats.local_properties_ms);
        }
        surface_stats.local_properties_count++;

        {
            KRAFT_TIMING_STATS_BEGIN(draw_geometry_timer);
            // Static geometry shares one buffer, so it's rarely set again
            if (draw.index_buffer != last_index_buffer) {
                device->SetIndexBuffer({.GPUBuffer = draw.index_buffer});
                last_index_buffer = draw.index_buffer;
            }

            device->DrawIndexed(draw.index_count, draw.index_offset / sizeof(u32));
            KRAFT_TIMING_STATS_ACCUM(draw_geometry_timer, surface_stats.draw_geometry_ms);
        }
        surface_stats.draw_call_count++;
    }

    if (!this->is_swapchain) {
        KRAFT_TIMING_STATS_BEGIN(end_surface_timer);
        device->EndDrawing();
        KRAFT_TIMING_STATS_ACCUM(end_surface_timer, surface_stats.end_surface_ms);
    }

    // Reset active variant
    {
        KRAFT_TIMING_STATS_BEGIN(reset_active_variant_timer);
        ShaderSystem::SetActiveVariant({});
        KRAFT_TIMING_STATS_ACCUM(reset_active_variant_timer, surface_stats.reset_active_variant_ms);
    }

    KRAFT_TIMING_STATS_ACCUM2(surface_end_timer, frame_stats.total_ms, surface_stats.end_total_ms);
}

RendererFrontend* CreateRendererFrontend(const RendererOptions* opts) {
    KASSERT(g_Renderer == nullptr);
    if (opts->backend != RendererBackendType::RENDERER_BACKEND_TYPE_VULKAN) {
        KERROR("[CreateRendererFrontend]: The 3D renderer draws only with Vulkan (RENDERER_BACKEND_TYPE_VULKAN)");
        return nullptr;
    }

    renderer_data_internal.arena = CreateArena({
        .ChunkSize = KRAFT_SIZE_MB(1),
        .Alignment = 64,
    });

    g_Renderer = ArenaPush(renderer_data_internal.arena, RendererFrontend);
    g_Renderer->settings = ArenaPush(renderer_data_internal.arena, RendererOptions);
    MemCpy(g_Renderer->settings, opts, sizeof(RendererOptions));

    renderer_data_internal.device = &g_vulkan_graphics_device;
    g_Device = &g_vulkan_graphics_device.gpu;

    GraphicsDeviceDescription description = {
        .window = Platform::GetWindow(),
        .gpu_preference = opts->gpu_preference,
        .present_mode = opts->vsync ? 0u : 1u,
#if defined(KRAFT_RENDERER_DEBUG)
        .enable_validation = true,
#endif
        .frames_in_flight = 2,
        .features_3d = true,
        .present_one_to_one = opts->present_one_to_one,
        .allow_capture = opts->allow_frame_capture,
        .vulkan_driver_hint_path = opts->gpu_driver_hint_path,
        // Texture handles are used as indices into the bindless array
        .texture_capacity = KRAFT_RENDERER__MAX_GLOBAL_TEXTURES,
    };

    if (!renderer_data_internal.device->Init(&description)) {
        KERROR("[CreateRendererFrontend]: The graphics API couldn't start");

        // So it can be called again
        DestroyArena(renderer_data_internal.arena);
        renderer_data_internal = {};
        g_Renderer = nullptr;
        g_Device = nullptr;
        return nullptr;
    }

    // As many samples as the GPU supports, up to what was asked for
    u8 sample_count = 8;
    while (sample_count > 1 && (sample_count > opts->msaa_samples || !(g_Device->sample_counts & sample_count))) {
        sample_count /= 2;
    }

    g_Renderer->settings->msaa_samples = sample_count;
    if (sample_count > 1) {
        KINFO("[CreateRendererFrontend]: MSAA enabled with %dx samples", (int)sample_count);
    }

    g_Renderer->Init();

    return g_Renderer;
}

void DestroyRendererFrontend(RendererFrontend* instance) {
    FrameCaptureFree(&renderer_data_internal.capture);
    renderer_data_internal.device->Shutdown();
    DestroyArena(renderer_data_internal.arena);
}

SpriteBatch* CreateSpriteBatch(ArenaAllocator* arena, u16 batch_size) {
    u32          vertex_count = batch_size * 4;
    u32          index_count = batch_size * 6;
    SpriteBatch* batch = ArenaPush(arena, SpriteBatch);
    batch->vertices = ArenaPushArray(arena, Vertex2D, vertex_count);
    batch->indices = ArenaPushArray(arena, u32, index_count);

    // We will write the indices once
    for (u16 i = 0; i < batch_size; i++) {
        u32 base = i * 4;
        batch->indices[i * 6 + 0] = base + 0;
        batch->indices[i * 6 + 1] = base + 1;
        batch->indices[i * 6 + 2] = base + 2;
        batch->indices[i * 6 + 3] = base + 2;
        batch->indices[i * 6 + 4] = base + 3;
        batch->indices[i * 6 + 5] = base + 0;
    }

    // Now upload everythang!
    batch->geometry = GeometrySystem::AcquireGeometryWithData({
        .VertexCount = vertex_count,
        .IndexCount = index_count,
        .VertexSize = sizeof(Vertex2D),
        .IndexSize = sizeof(u32),
        .Vertices = batch->vertices,
        .Indices = batch->indices,
    });
    batch->quad_count = 0;
    batch->max_quad_count = batch_size;

    return batch;
}

void BeginSpriteBatch(SpriteBatch* batch, Material* material) {
    batch->material = material;
    batch->quad_count = 0;
}

bool DrawQuad(SpriteBatch* batch, vec2 position, vec2 size, vec2 uv_min, vec2 uv_max, vec4 color) {
    if (batch->quad_count == batch->max_quad_count) {
        KWARN("[SpriteBatch::DrawQuad]: Batch is already full");
        return false;
    }

    batch->vertices[batch->quad_count * 4 + 0] = Vertex2D{
        .Position = {position.x + size.x, position.y + size.y},
        .UV = {uv_max.x, uv_max.y},
        .Color = color,
    };

    batch->vertices[batch->quad_count * 4 + 1] = Vertex2D{
        .Position = {position.x + size.x, position.y},
        .UV = {uv_max.x, uv_min.y},
        .Color = color,
    };

    batch->vertices[batch->quad_count * 4 + 2] = Vertex2D{
        .Position = {position.x, position.y},
        .UV = {uv_min.x, uv_min.y},
        .Color = color,
    };

    batch->vertices[batch->quad_count * 4 + 3] = Vertex2D{
        .Position = {position.x, position.y + size.y},
        .UV = {uv_min.x, uv_max.y},
        .Color = color,
    };

    batch->quad_count += 1;

    return true;
}

bool DrawQuad(SpriteBatch* batch, vec2 p0, vec2 p1, vec2 p2, vec2 p3, vec2 uv_min, vec2 uv_max, vec4 color) {
    if (batch->quad_count == batch->max_quad_count) {
        KWARN("[SpriteBatch::DrawQuad]: Batch is already full");
        return false;
    }

    batch->vertices[batch->quad_count * 4 + 0] = Vertex2D{
        .Position = p0,
        .UV = {uv_max.x, uv_max.y},
        .Color = color,
    };

    batch->vertices[batch->quad_count * 4 + 1] = Vertex2D{
        .Position = p1,
        .UV = {uv_max.x, uv_min.y},
        .Color = color,
    };

    batch->vertices[batch->quad_count * 4 + 2] = Vertex2D{
        .Position = p2,
        .UV = {uv_min.x, uv_min.y},
        .Color = color,
    };

    batch->vertices[batch->quad_count * 4 + 3] = Vertex2D{
        .Position = p3,
        .UV = {uv_min.x, uv_max.y},
        .Color = color,
    };

    batch->quad_count += 1;

    return true;
}

void EndSpriteBatch(SpriteBatch* batch) {
    g_Renderer->UpdateGeometry(
        batch->geometry,
        batch->quad_count * 4,
        batch->vertices,
        sizeof(Vertex2D),
        0,
        nullptr, // We don't want to update indices again
        sizeof(u32)
    );

    batch->geometry->DrawData.IndexCount = batch->quad_count * 6;
}

//
// SpriteBatch
//

} // namespace kraft::r
