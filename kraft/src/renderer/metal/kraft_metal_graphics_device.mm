#pragma once

#include <renderer/metal/kraft_metal_resource_manager.mm>

namespace kraft::r {

struct MetalGraphics
{
    ArenaAllocator* arena;
    Window*         window;
    NSWindow*       ns_window;
    CAMetalLayer*   layer;
    bool            capturable;

    // The frame's objects are autoreleased into frame_pool
    NSAutoreleasePool*          frame_pool;
    id<CAMetalDrawable>         drawable;
    id<MTLCommandBuffer>        command_buffer;
    id<MTLRenderCommandEncoder> encoder;
    u32                         width, height;

    // Already set on the encoder, so it isn't set again
    u64                 push_constant_stages;
    id<MTLSamplerState> bound_samplers[KRAFT_METAL_MAX_BIND_GROUP_ENTRIES];

    // Metal takes these with each draw
    id<MTLBuffer> index_buffer;
    u64           index_buffer_offset;
};

static MetalGraphics g_metal_graphics;

static void MetalGraphicsShutdown() {
    if (!g_metal_device.device) {
        return;
    }

    MetalWaitForGpu();
    if (g_metal_resources) {
        MetalDestroyResourceManager();
        ResourceManager = nullptr;
    }

    if (g_metal_graphics.layer && g_metal_graphics.ns_window.contentView.layer == g_metal_graphics.layer) {
        g_metal_graphics.ns_window.contentView.layer = nil;
    }

    [g_metal_graphics.layer release];
    MetalDestroyDevice();
    if (g_metal_graphics.arena) {
        DestroyArena(g_metal_graphics.arena);
    }

    g_metal_graphics = {};
}

static bool MetalGraphicsInit(const GraphicsDeviceDescription* description) {
    if (description->draw_overlay) {
        KERROR("[metal] Only Vulkan can draw over the 3D renderer's frames");
        return false;
    }

    if (ResourceManager) {
        KERROR("[metal] Another renderer has already started a graphics API, and only one runs at a time");
        return false;
    }

    f64     init_start = Platform::GetAbsoluteTime();
    Window* window = description->window;
    @autoreleasepool {
        g_metal_graphics.window = window;
        g_metal_graphics.ns_window = glfwGetCocoaWindow(window->PlatformWindowHandle);
        if (!g_metal_graphics.ns_window || !MetalCreateDevice(description)) {
            g_metal_graphics = {};
            return false;
        }

        f64 device_created = Platform::GetAbsoluteTime();

        CAMetalLayer* layer = [[CAMetalLayer alloc] init];
        layer.device = g_metal_device.device;
        layer.pixelFormat = MTLPixelFormatBGRA8Unorm;

        // Colors are sRGB; the system converts them for the display
        CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        layer.colorspace = srgb;
        CGColorSpaceRelease(srgb);
        layer.opaque = YES;

        // Metal has no mailbox, so that presents immediately too
        layer.displaySyncEnabled = description->present_mode == 0;

        // Don't stretch the last frame while the window is resized
        layer.contentsGravity = kCAGravityTopLeft;

        // Copyable drawables lose some optimizations, so only use them when the app captures frames
        layer.framebufferOnly = description->allow_capture ? NO : YES;
        layer.contentsScale = g_metal_graphics.ns_window.backingScaleFactor;
        layer.drawableSize = CGSizeMake(window->FramebufferWidth, window->FramebufferHeight);

        NSView* view = g_metal_graphics.ns_window.contentView;
        view.layer = layer;
        view.wantsLayer = YES;
        g_metal_graphics.layer = layer;
        g_metal_graphics.capturable = description->allow_capture;

        g_metal_graphics.arena = CreateArena({.ChunkSize = KRAFT_SIZE_KB(256), .Alignment = 64});
        ResourceManager = MetalCreateResourceManager(g_metal_graphics.arena, description->texture_capacity);
        window->FramebufferResized = false;
        KINFO(
            "[metal] init %.1f ms: device %.1f, layer %.1f (%dx%d pixels for %dx%d points at scale %.2f, present %s)",
            (Platform::GetAbsoluteTime() - init_start) * 1000.0,
            (device_created - init_start) * 1000.0,
            (Platform::GetAbsoluteTime() - device_created) * 1000.0,
            window->FramebufferWidth,
            window->FramebufferHeight,
            window->Width,
            window->Height,
            (f64)g_metal_graphics.ns_window.backingScaleFactor,
            g_metal_graphics.layer.displaySyncEnabled ? "vsynced" : "immediate"
        );
    }

    return true;
}

static bool MetalGraphicsBeginFrame(GraphicsFrame* out_frame) {
    Window* window = g_metal_graphics.window;
    if (window->FramebufferWidth <= 0 || window->FramebufferHeight <= 0) {
        return false;
    }

    // Only one frame in flight, so input stays fresh
    g_metal_graphics.frame_pool = [[NSAutoreleasePool alloc] init];
    dispatch_semaphore_wait(g_metal_device.frame_done, DISPATCH_TIME_FOREVER);
    g_metal_device.recording = true;
    ResourceManager->StartFrame(0);

    // Read the size again, because the display's scale can arrive after the resize event
    // With the old size, the frame would show at half size in a corner
    NSView* view = g_metal_graphics.ns_window.contentView;
    NSRect  pixels = [view convertRectToBacking:view.bounds];
    i32     pixel_width = (i32)(NSWidth(pixels) + 0.5);
    i32     pixel_height = (i32)(NSHeight(pixels) + 0.5);
    if (pixel_width > 0 && pixel_height > 0 && (pixel_width != window->FramebufferWidth || pixel_height != window->FramebufferHeight)) {
        KINFO("[metal] the window is %dx%d pixels, where it was last reported %dx%d", pixel_width, pixel_height, window->FramebufferWidth, window->FramebufferHeight);
        window->FramebufferWidth = pixel_width;
        window->FramebufferHeight = pixel_height;
    }

    // Resize before drawing, so the frame is the right size; disable actions or the scale change animates
    CAMetalLayer* layer = g_metal_graphics.layer;
    CGFloat       scale = g_metal_graphics.ns_window.backingScaleFactor;
    CGSize        size = CGSizeMake(window->FramebufferWidth, window->FramebufferHeight);
    if (layer.contentsScale != scale || !CGSizeEqualToSize(layer.drawableSize, size)) {
        if (layer.contentsScale != scale) {
            KINFO("[metal] scale %.2f, %dx%d pixels for %dx%d points", (f64)scale, window->FramebufferWidth, window->FramebufferHeight, window->Width, window->Height);
        }

        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        layer.contentsScale = scale;
        layer.drawableSize = size;
        [CATransaction commit];
    }

    window->FramebufferResized = false;

    g_metal_graphics.drawable = [g_metal_graphics.layer nextDrawable];
    if (!g_metal_graphics.drawable) {
        g_metal_device.recording = false;
        dispatch_semaphore_signal(g_metal_device.frame_done);
        [g_metal_graphics.frame_pool drain];
        g_metal_graphics.frame_pool = nil;
        return false;
    }

    g_metal_graphics.width = (u32)g_metal_graphics.drawable.texture.width;
    g_metal_graphics.height = (u32)g_metal_graphics.drawable.texture.height;

    // Unretained is safe because destroyed resources are kept until the GPU is done with them
    g_metal_graphics.command_buffer = [g_metal_device.queue commandBufferWithUnretainedReferences];
    *out_frame = {.width = g_metal_graphics.width, .height = g_metal_graphics.height};
    return true;
}

static bool MetalGraphicsEndFrame(FrameCapture* capture, const PixelRect* changed, u32 changed_count) {
    (void)changed;
    (void)changed_count;

    id<MTLCommandBuffer> command_buffer = g_metal_graphics.command_buffer;
    id<MTLBuffer>        capture_buffer = nil;
    u32                  width = g_metal_graphics.width;
    u32                  height = g_metal_graphics.height;
    if (capture && g_metal_graphics.capturable) {
        capture_buffer = [g_metal_device.device newBufferWithLength:(NSUInteger)width * height * 4 options:MTLResourceStorageModeShared];
        id<MTLBlitCommandEncoder> blit = [command_buffer blitCommandEncoder];
        [blit copyFromTexture:g_metal_graphics.drawable.texture
                         sourceSlice:0
                         sourceLevel:0
                        sourceOrigin:MTLOriginMake(0, 0, 0)
                          sourceSize:MTLSizeMake(width, height, 1)
                            toBuffer:capture_buffer
                   destinationOffset:0
              destinationBytesPerRow:(NSUInteger)width * 4
            destinationBytesPerImage:(NSUInteger)width * height * 4];
        [blit endEncoding];
    }

    dispatch_semaphore_t frame_done = g_metal_device.frame_done;
    [command_buffer addCompletedHandler:^(id<MTLCommandBuffer> finished) {
      (void)finished;
      dispatch_semaphore_signal(frame_done);
    }];
    [command_buffer presentDrawable:g_metal_graphics.drawable];
    [command_buffer commit];

    if (capture_buffer) {
        [command_buffer waitUntilCompleted];
        CopyFrameRowsToRgba(FrameCaptureAllocate(capture, width, height), (const u8*)capture_buffer.contents, (u64)width * 4, width, height, true);
        [capture_buffer release];
    } else if (capture) {
        KWARN("[metal] The frame can't be read back without GraphicsDeviceDescription::allow_capture");
        FrameCaptureFree(capture);
    }

    g_metal_device.recording = false;
    g_metal_graphics.drawable = nil;
    g_metal_graphics.command_buffer = nil;
    [g_metal_graphics.frame_pool drain];
    g_metal_graphics.frame_pool = nil;
    ResourceManager->EndFrame(0);
    return true;
}

static void MetalGraphicsBeginDrawing(const DrawingDescription& description) {
    KASSERTM(description.into_frame && !description.depth && !description.multisampled_color && !description.flip_y, "Metal only draws into the frame here, without depth or MSAA");
    // No partial redraw on Metal yet
    KASSERT(description.area_count == 0);

    MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = g_metal_graphics.drawable.texture;
    pass.colorAttachments[0].loadAction = description.clear_color ? MTLLoadActionClear : MTLLoadActionLoad;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    if (description.clear_color) {
        const Vec4f* color = description.clear_color;
        pass.colorAttachments[0].clearColor = MTLClearColorMake(color->r, color->g, color->b, color->a);
    }

    // The viewport and scissor start out covering the whole frame
    g_metal_graphics.encoder = [g_metal_graphics.command_buffer renderCommandEncoderWithDescriptor:pass];
    MemZero(g_metal_graphics.bound_samplers, sizeof(g_metal_graphics.bound_samplers));
}

static void MetalGraphicsEndDrawing() {
    [g_metal_graphics.encoder endEncoding];
    g_metal_graphics.encoder = nil;
}

static void MetalGraphicsSetPipeline(Handle<Pipeline> handle) {
    MetalPipeline* pipeline = g_metal_resources->pipeline_pool.Get(handle);
    [g_metal_graphics.encoder setRenderPipelineState:pipeline->state];
    [g_metal_graphics.encoder setCullMode:pipeline->cull_mode];
    [g_metal_graphics.encoder setFrontFacingWinding:MTLWindingCounterClockwise];
    [g_metal_graphics.encoder setTriangleFillMode:pipeline->fill_mode];
    g_metal_graphics.push_constant_stages = pipeline->push_constant_stages;
}

static void MetalGraphicsSetConstants(const void* data, u32 size) {
    if (g_metal_graphics.push_constant_stages & (SHADER_STAGE_FLAGS_VERTEX | SHADER_STAGE_FLAGS_ALL)) {
        [g_metal_graphics.encoder setVertexBytes:data length:size atIndex:KRAFT_METAL_CONSTANTS_BUFFER_INDEX];
    }

    if (g_metal_graphics.push_constant_stages & (SHADER_STAGE_FLAGS_FRAGMENT | SHADER_STAGE_FLAGS_ALL)) {
        [g_metal_graphics.encoder setFragmentBytes:data length:size atIndex:KRAFT_METAL_CONSTANTS_BUFFER_INDEX];
    }
}

static void MetalGraphicsSetVertexBuffer(BufferView vertices) {
    [g_metal_graphics.encoder setVertexBuffer:g_metal_resources->buffer_pool.Get(vertices.GPUBuffer)->buffer offset:vertices.Offset atIndex:KRAFT_METAL_VERTEX_BUFFER_INDEX];
}

static void MetalGraphicsSetIndexBuffer(BufferView indices) {
    g_metal_graphics.index_buffer = g_metal_resources->buffer_pool.Get(indices.GPUBuffer)->buffer;
    g_metal_graphics.index_buffer_offset = indices.Offset;
}

static void MetalGraphicsSetBindGroup(Handle<BindGroup> handle) {
    id<MTLRenderCommandEncoder> encoder = g_metal_graphics.encoder;
    MetalBindGroup*             bind_group = g_metal_resources->bind_group_pool.Get(handle);
    bool                        vertex = (bind_group->stages & (SHADER_STAGE_FLAGS_VERTEX | SHADER_STAGE_FLAGS_ALL)) != 0;
    bool                        fragment = (bind_group->stages & (SHADER_STAGE_FLAGS_FRAGMENT | SHADER_STAGE_FLAGS_ALL)) != 0;
    for (u32 i = 0; i < bind_group->entry_count; i++) {
        auto* entry = &bind_group->entries[i];
        if (entry->texture && fragment) {
            [encoder setFragmentTexture:entry->texture atIndex:entry->slot];
        }

        if (entry->texture && vertex) {
            [encoder setVertexTexture:entry->texture atIndex:entry->slot];
        }

        bool tracked = entry->slot < KRAFT_C_ARRAY_SIZE(g_metal_graphics.bound_samplers);
        if (!entry->sampler || (tracked && g_metal_graphics.bound_samplers[entry->slot] == entry->sampler)) {
            continue;
        }

        // Set for both stages so bound_samplers covers both
        [encoder setFragmentSamplerState:entry->sampler atIndex:entry->slot];
        [encoder setVertexSamplerState:entry->sampler atIndex:entry->slot];
        if (tracked) {
            g_metal_graphics.bound_samplers[entry->slot] = entry->sampler;
        }
    }
}

static void MetalGraphicsSetScissor(PixelRect rect) {
    [g_metal_graphics.encoder setScissorRect:MTLScissorRect{(NSUInteger)rect.x, (NSUInteger)rect.y, (NSUInteger)rect.width, (NSUInteger)rect.height}];
}

static void MetalGraphicsDraw(u32 vertex_count, u32 first_vertex) {
    [g_metal_graphics.encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:first_vertex vertexCount:vertex_count];
}

static void MetalGraphicsDrawIndexed(u32 index_count, u32 first_index) {
    [g_metal_graphics.encoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle
                                         indexCount:index_count
                                          indexType:MTLIndexTypeUInt32
                                        indexBuffer:g_metal_graphics.index_buffer
                                  indexBufferOffset:g_metal_graphics.index_buffer_offset + (u64)first_index * sizeof(u32)];
}

static Format::Enum MetalGraphicsFrameFormat() {
    return Format::BGRA8_UNORM;
}

static bool MetalGraphicsIsVsynced() {
    return g_metal_graphics.layer.displaySyncEnabled;
}

static const char* MetalGraphicsGpuName() {
    return g_metal_device.gpu_name;
}

static const char* MetalGraphicsApiName() {
    return "metal";
}

static const char* MetalGraphicsApiTitle() {
    return "Metal";
}

GraphicsDevice g_metal_graphics_device = {
    .type = RENDERER_BACKEND_TYPE_METAL,
    .swizzles_textures = true,
    .supports_partial_redraw = false,
    .Init = MetalGraphicsInit,
    .Shutdown = MetalGraphicsShutdown,
    .WaitForFrame = nullptr,
    .BeginFrame = MetalGraphicsBeginFrame,
    .EndFrame = MetalGraphicsEndFrame,
    .AbandonFrame = nullptr,
    .ReadFrame = nullptr,
    .BeginDrawing = MetalGraphicsBeginDrawing,
    .EndDrawing = MetalGraphicsEndDrawing,
    .SetPipeline = MetalGraphicsSetPipeline,
    .SetConstants = MetalGraphicsSetConstants,
    .SetVertexBuffer = MetalGraphicsSetVertexBuffer,
    .SetIndexBuffer = MetalGraphicsSetIndexBuffer,
    .SetBindGroup = MetalGraphicsSetBindGroup,
    .SetBindings = nullptr,
    .SetScissor = MetalGraphicsSetScissor,
    .Draw = MetalGraphicsDraw,
    .DrawIndexed = MetalGraphicsDrawIndexed,
    .FrameFormat = MetalGraphicsFrameFormat,
    .IsVsynced = MetalGraphicsIsVsynced,
    .GpuName = MetalGraphicsGpuName,
    .ApiName = MetalGraphicsApiName,
    .ApiTitle = MetalGraphicsApiTitle,
};

} // namespace kraft::r
