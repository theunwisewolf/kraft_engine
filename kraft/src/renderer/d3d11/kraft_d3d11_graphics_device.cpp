#pragma once

#include <renderer/d3d11/kraft_d3d11_resource_manager.cpp>

namespace kraft::r {

struct D3d11Graphics
{
    ArenaAllocator* arena;
    Window*         window;

    IDXGISwapChain2*        swap_chain;
    ID3D11RenderTargetView* target;
    u32                     width, height;
    u32                     present_interval;
    u32                     present_flags;
    u32                     swap_chain_flags;
    // Signaled when the display is ready for another frame; null without vsync
    HANDLE                  frame_waitable;
    // Already waited for this frame, so don't wait again
    bool                    frame_slot_held;
    // See GraphicsFrame::fresh
    bool                    images_fresh;

    // Push constants, at register b0
    ID3D11Buffer*        constants;
    u8                   constants_data[KRAFT_GRAPHICS_MAX_CONSTANTS_SIZE];
    // One per s register; textures often share a sampler, so this avoids setting it again
    ID3D11SamplerState*  bound_samplers[KRAFT_D3D11_MAX_BIND_GROUP_ENTRIES];
    const D3d11Pipeline* pipeline;
};

static D3d11Graphics g_d3d11_graphics;

static void D3d11GraphicsCreateTarget() {
    ID3D11Texture2D* back_buffer = nullptr;
    KRAFT_D3D11_CHECK(g_d3d11_graphics.swap_chain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back_buffer));
    KRAFT_D3D11_CHECK(g_d3d11_device.device->CreateRenderTargetView(back_buffer, nullptr, &g_d3d11_graphics.target));
    D3D11_TEXTURE2D_DESC desc = {};
    back_buffer->GetDesc(&desc);
    back_buffer->Release();

    g_d3d11_graphics.width = desc.Width;
    g_d3d11_graphics.height = desc.Height;
    g_d3d11_graphics.images_fresh = true;
}

static void D3d11GraphicsShutdown() {
    if (g_d3d11_device.context) {
        g_d3d11_device.context->ClearState();
        g_d3d11_device.context->Flush();
    }

    D3d11Release(&g_d3d11_graphics.constants);
    D3d11Release(&g_d3d11_graphics.target);
    if (g_d3d11_graphics.frame_waitable) {
        CloseHandle(g_d3d11_graphics.frame_waitable);
    }

    D3d11Release(&g_d3d11_graphics.swap_chain);
    if (g_d3d11_resources) {
        D3d11DestroyResourceManager();
        ResourceManager = nullptr;
    }

    D3d11DestroyDevice();
    if (g_d3d11_graphics.arena) {
        DestroyArena(g_d3d11_graphics.arena);
    }

    g_d3d11_graphics = {};
}

static bool D3d11GraphicsInit(const GraphicsDeviceDescription* description) {
    if (description->draw_overlay) {
        KERROR("[d3d11] Only Vulkan can draw over the 3D renderer's frames");
        return false;
    }

    if (ResourceManager) {
        KERROR("[d3d11] Another renderer has already started a graphics API, and only one runs at a time");
        return false;
    }

    f64            init_start = Platform::GetAbsoluteTime();
    IDXGIFactory2* factory = nullptr;
    g_d3d11_graphics.window = description->window;
    if (!D3d11CreateDevice(description, &factory)) {
        g_d3d11_graphics = {};
        return false;
    }

    // A partial redraw starts by clearing the parts it draws
    g_d3d11_graphics_device.supports_partial_redraw = g_d3d11_device.context_clear_view != nullptr;

    f64 device_created = Platform::GetAbsoluteTime();

    // Immediate mode needs tearing support; Direct3D 11 has no mailbox, so that presents immediately too
    BOOL tearing = FALSE;
    if (description->present_mode == 2) {
        IDXGIFactory5* with_tearing = nullptr;
        if (SUCCEEDED(factory->QueryInterface(__uuidof(IDXGIFactory5), (void**)&with_tearing))) {
            with_tearing->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof(tearing));
            with_tearing->Release();
        }
    }

    g_d3d11_graphics.present_interval = description->present_mode == 0 ? 1 : 0;
    g_d3d11_graphics.present_flags = tearing ? DXGI_PRESENT_ALLOW_TEARING : 0;

    // With vsync, wait for the display before each frame so only one is queued and input stays fresh
    // Without it, that wait would only slow frames down
    bool waitable = g_d3d11_graphics.present_interval > 0;
    g_d3d11_graphics.swap_chain_flags = (waitable ? DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT : 0) | (tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0);

    HWND                  hwnd = glfwGetWin32Window(description->window->PlatformWindowHandle);
    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Width = (UINT)description->window->FramebufferWidth;
    desc.Height = (UINT)description->window->FramebufferHeight;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    // DXGI_SCALING_STRETCH would stretch the last frame while the window is resized, which makes text wobble
    desc.Scaling = DXGI_SCALING_NONE;
    // Sequential keeps the back buffer's contents, so a frame only has to redraw what changed
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    desc.Flags = g_d3d11_graphics.swap_chain_flags;

    IDXGISwapChain1* swap_chain = nullptr;
    HRESULT          made = factory->CreateSwapChainForHwnd(g_d3d11_device.device, hwnd, &desc, nullptr, nullptr, &swap_chain);
    if (FAILED(made)) {
        KERROR("[d3d11] CreateSwapChainForHwnd failed: 0x%08X", (unsigned)made);
        D3d11Release(&factory);
        D3d11GraphicsShutdown();
        return false;
    }

    // Stops Alt+Enter from switching to exclusive fullscreen
    factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
    D3d11Release(&factory);
    KRAFT_D3D11_CHECK(swap_chain->QueryInterface(__uuidof(IDXGISwapChain2), (void**)&g_d3d11_graphics.swap_chain));
    swap_chain->Release();
    if (waitable) {
        KRAFT_D3D11_CHECK(g_d3d11_graphics.swap_chain->SetMaximumFrameLatency(1));
        g_d3d11_graphics.frame_waitable = g_d3d11_graphics.swap_chain->GetFrameLatencyWaitableObject();
    }

    D3d11GraphicsCreateTarget();

    g_d3d11_graphics.arena = CreateArena({.ChunkSize = KRAFT_SIZE_KB(256), .Alignment = 64});
    ResourceManager = D3d11CreateResourceManager(g_d3d11_graphics.arena, description->texture_capacity);

    D3D11_BUFFER_DESC constants = {};
    constants.ByteWidth = KRAFT_GRAPHICS_MAX_CONSTANTS_SIZE;
    constants.Usage = D3D11_USAGE_DEFAULT;
    constants.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA zeros = {g_d3d11_graphics.constants_data, 0, 0};
    KRAFT_D3D11_CHECK(g_d3d11_device.device->CreateBuffer(&constants, &zeros, &g_d3d11_graphics.constants));

    // Showing the window sets this, but the swapchain is already the right size
    description->window->FramebufferResized = false;
    KINFO(
        "[d3d11] init %.1f ms: device %.1f, swapchain %.1f (%ux%u, sync interval %u%s)",
        (Platform::GetAbsoluteTime() - init_start) * 1000.0,
        (device_created - init_start) * 1000.0,
        (Platform::GetAbsoluteTime() - device_created) * 1000.0,
        g_d3d11_graphics.width,
        g_d3d11_graphics.height,
        g_d3d11_graphics.present_interval,
        (g_d3d11_graphics.present_flags & DXGI_PRESENT_ALLOW_TEARING) ? ", tearing" : ""
    );
    return true;
}

// Waits until the swapchain can take another frame
// Waiting twice without a present in between would block until the timeout, so frame_slot_held skips the second wait
static void D3d11GraphicsWaitForFrame() {
    Window* window = g_d3d11_graphics.window;
    if (g_d3d11_graphics.frame_waitable && !g_d3d11_graphics.frame_slot_held && window->FramebufferWidth > 0 && window->FramebufferHeight > 0) {
        WaitForSingleObjectEx(g_d3d11_graphics.frame_waitable, 1000, TRUE);
        g_d3d11_graphics.frame_slot_held = true;
    }
}

static bool D3d11GraphicsBeginFrame(GraphicsFrame* out_frame) {
    Window* window = g_d3d11_graphics.window;
    if (window->FramebufferWidth <= 0 || window->FramebufferHeight <= 0) {
        return false;
    }

    D3d11GraphicsWaitForFrame();

    // Restoring a minimized window reports a resize even when the size is the same
    window->FramebufferResized = false;
    if ((u32)window->FramebufferWidth != g_d3d11_graphics.width || (u32)window->FramebufferHeight != g_d3d11_graphics.height) {
        f64 resize_start = Platform::GetAbsoluteTime();
        g_d3d11_device.context->OMSetRenderTargets(0, nullptr, nullptr);
        D3d11Release(&g_d3d11_graphics.target);
        KRAFT_D3D11_CHECK(g_d3d11_graphics.swap_chain->ResizeBuffers(0, (UINT)window->FramebufferWidth, (UINT)window->FramebufferHeight, DXGI_FORMAT_UNKNOWN, g_d3d11_graphics.swap_chain_flags));
        D3d11GraphicsCreateTarget();

        // Resizing a window does this every frame, so only log the slow ones
        f64 resize_ms = (Platform::GetAbsoluteTime() - resize_start) * 1000.0;
        if (resize_ms > 4.0) {
            KINFO("[d3d11] swapchain %ux%u, %.1f ms", g_d3d11_graphics.width, g_d3d11_graphics.height, resize_ms);
        }
    }

    ResourceManager->StartFrame(0);
    *out_frame = {.width = g_d3d11_graphics.width, .height = g_d3d11_graphics.height, .fresh = g_d3d11_graphics.images_fresh};
    g_d3d11_graphics.images_fresh = false;
    return true;
}

static void D3d11GraphicsReadFrame(FrameCapture* capture) {
    ID3D11Texture2D* back_buffer = nullptr;
    if (FAILED(g_d3d11_graphics.swap_chain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back_buffer))) {
        FrameCaptureFree(capture);
        return;
    }

    u32                      width = g_d3d11_graphics.width;
    u32                      height = g_d3d11_graphics.height;
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    ID3D11Texture2D*         readable = D3d11CopyToReadable(back_buffer, 0, 0, width, height, &mapped);
    back_buffer->Release();
    if (!readable) {
        FrameCaptureFree(capture);
        return;
    }

    CopyFrameRowsToRgba(FrameCaptureAllocate(capture, width, height), (const u8*)mapped.pData, mapped.RowPitch, width, height, true);
    g_d3d11_device.context->Unmap(readable, 0);
    readable->Release();
}

static void D3d11GraphicsFinishFrame() {
    D3d11UnmapBuffers();
    ResourceManager->EndFrame(0);

#if defined(KRAFT_DEBUG)
    // Log the debug layer's messages here, because it has no callback
    ID3D11InfoQueue* queue = g_d3d11_device.info_queue;
    if (queue) {
        TempArena scratch = ScratchBegin(nullptr, 0);
        UINT64    count = queue->GetNumStoredMessages();
        for (UINT64 index = 0; index < count; index++) {
            SIZE_T length = 0;
            queue->GetMessage(index, nullptr, &length);
            D3D11_MESSAGE* message = (D3D11_MESSAGE*)ArenaPushArrayNoZero(scratch.arena, u8, length);
            if (SUCCEEDED(queue->GetMessage(index, message, &length)) && message->Severity <= D3D11_MESSAGE_SEVERITY_WARNING) {
                KERROR("[d3d11] %.*s", (int)message->DescriptionByteLength, message->pDescription);
            }
        }

        queue->ClearStoredMessages();
        ScratchEnd(scratch);
    }
#endif
}

static D3D11_RECT ToD3d11Rect(PixelRect rect) {
    return D3D11_RECT{rect.x, rect.y, rect.x + rect.width, rect.y + rect.height};
}

static bool D3d11GraphicsEndFrame(FrameCapture* capture, const PixelRect* changed, u32 changed_count) {
    // Has to happen before the present
    if (capture) {
        D3d11GraphicsReadFrame(capture);
    }

    // Tells the compositor which parts changed
    KASSERT(changed_count <= KRAFT_GRAPHICS_MAX_FRAME_AREAS);
    D3D11_RECT rects[KRAFT_GRAPHICS_MAX_FRAME_AREAS];
    for (u32 i = 0; i < changed_count; i++) {
        rects[i] = ToD3d11Rect(changed[i]);
    }

    DXGI_PRESENT_PARAMETERS parameters = {changed_count, changed_count > 0 ? rects : nullptr, nullptr, nullptr};
    HRESULT                 presented = g_d3d11_graphics.swap_chain->Present1(g_d3d11_graphics.present_interval, g_d3d11_graphics.present_flags, &parameters);
    g_d3d11_graphics.frame_slot_held = false;
    if (presented == DXGI_ERROR_DEVICE_REMOVED || presented == DXGI_ERROR_DEVICE_RESET) {
        KERROR("[d3d11] the graphics device was lost: 0x%08X, reason 0x%08X", (unsigned)presented, (unsigned)g_d3d11_device.device->GetDeviceRemovedReason());
        KASSERTM(false, "graphics device lost");
    }

    D3d11GraphicsFinishFrame();
    return true;
}

static void D3d11GraphicsAbandonFrame() {
    D3d11GraphicsFinishFrame();
}

static void D3d11GraphicsBeginDrawing(const DrawingDescription& description) {
    KASSERTM(description.into_frame && !description.depth && !description.multisampled_color && !description.flip_y, "Direct3D 11 only draws into the frame, without depth or MSAA");
    ID3D11DeviceContext* context = g_d3d11_device.context;

    // A present unbinds the render target, so set it again every frame
    context->OMSetRenderTargets(1, &g_d3d11_graphics.target, nullptr);
    if (description.clear_color) {
        f32 color[4] = {description.clear_color->r, description.clear_color->g, description.clear_color->b, description.clear_color->a};
        if (description.area_count > 0) {
            KASSERT(description.area_count <= KRAFT_GRAPHICS_MAX_FRAME_AREAS && g_d3d11_device.context_clear_view);
            D3D11_RECT rects[KRAFT_GRAPHICS_MAX_FRAME_AREAS];
            for (u32 i = 0; i < description.area_count; i++) {
                rects[i] = ToD3d11Rect(description.areas[i]);
            }

            g_d3d11_device.context_clear_view->ClearView(g_d3d11_graphics.target, color, rects, description.area_count);
        } else {
            context->ClearRenderTargetView(g_d3d11_graphics.target, color);
        }
    }

    D3D11_VIEWPORT viewport = {0.0f, 0.0f, (f32)g_d3d11_graphics.width, (f32)g_d3d11_graphics.height, 0.0f, 1.0f};
    D3D11_RECT     scissor = {0, 0, (LONG)g_d3d11_graphics.width, (LONG)g_d3d11_graphics.height};
    context->RSSetViewports(1, &viewport);
    context->RSSetScissorRects(1, &scissor);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetConstantBuffers(0, 1, &g_d3d11_graphics.constants);
    context->PSSetConstantBuffers(0, 1, &g_d3d11_graphics.constants);
    MemZero(g_d3d11_graphics.bound_samplers, sizeof(g_d3d11_graphics.bound_samplers));
    g_d3d11_graphics.pipeline = nullptr;
}

static void D3d11GraphicsEndDrawing() {}

static void D3d11GraphicsSetPipeline(Handle<Pipeline> handle) {
    ID3D11DeviceContext* context = g_d3d11_device.context;
    const D3d11Pipeline* pipeline = g_d3d11_resources->pipeline_pool.Get(handle);
    const D3d11Pipeline* last = g_d3d11_graphics.pipeline;

    // render2d switches between two pipelines that only differ in the pixel shader, hundreds of times a frame, so set only what changed
    if (!last || last->vertex_shader != pipeline->vertex_shader) {
        context->VSSetShader(pipeline->vertex_shader, nullptr, 0);
        context->IASetInputLayout(pipeline->input_layout);
    }

    if (!last || last->pixel_shader != pipeline->pixel_shader) {
        context->PSSetShader(pipeline->pixel_shader, nullptr, 0);
    }

    if (!last || last->blend != pipeline->blend) {
        context->OMSetBlendState(pipeline->blend, nullptr, 0xFFFFFFFF);
    }

    if (!last || last->rasterizer != pipeline->rasterizer) {
        context->RSSetState(pipeline->rasterizer);
    }

    g_d3d11_graphics.pipeline = pipeline;
}

static void D3d11GraphicsSetConstants(const void* data, u32 size) {
    KASSERT(size <= KRAFT_GRAPHICS_MAX_CONSTANTS_SIZE);

    // The constants are usually the same as last frame
    if (MemCmp(g_d3d11_graphics.constants_data, data, size) != 0) {
        MemCpy(g_d3d11_graphics.constants_data, data, size);
        g_d3d11_device.context->UpdateSubresource(g_d3d11_graphics.constants, 0, nullptr, g_d3d11_graphics.constants_data, 0, 0);
    }
}

static void D3d11GraphicsSetVertexBuffer(BufferView vertices) {
    UINT stride = g_d3d11_graphics.pipeline->vertex_stride;
    UINT offset = (UINT)vertices.Offset;
    g_d3d11_device.context->IASetVertexBuffers(0, 1, &g_d3d11_resources->buffer_pool.Get(vertices.GPUBuffer)->buffer, &stride, &offset);
}

static void D3d11GraphicsSetIndexBuffer(BufferView indices) {
    g_d3d11_device.context->IASetIndexBuffer(g_d3d11_resources->buffer_pool.Get(indices.GPUBuffer)->buffer, DXGI_FORMAT_R32_UINT, (UINT)indices.Offset);
}

static void D3d11GraphicsSetBindGroup(Handle<BindGroup> handle) {
    ID3D11DeviceContext* context = g_d3d11_device.context;
    D3d11BindGroup*      bind_group = g_d3d11_resources->bind_group_pool.Get(handle);
    bool                 vertex = (bind_group->stages & (SHADER_STAGE_FLAGS_VERTEX | SHADER_STAGE_FLAGS_ALL)) != 0;
    bool                 fragment = (bind_group->stages & (SHADER_STAGE_FLAGS_FRAGMENT | SHADER_STAGE_FLAGS_ALL)) != 0;
    for (u32 i = 0; i < bind_group->entry_count; i++) {
        auto* entry = &bind_group->entries[i];
        if (entry->view && fragment) {
            context->PSSetShaderResources(entry->slot, 1, &entry->view);
        }

        if (entry->view && vertex) {
            context->VSSetShaderResources(entry->slot, 1, &entry->view);
        }

        bool tracked = entry->slot < KRAFT_C_ARRAY_SIZE(g_d3d11_graphics.bound_samplers);
        if (!entry->sampler || (tracked && g_d3d11_graphics.bound_samplers[entry->slot] == entry->sampler)) {
            continue;
        }

        // Set for both stages so bound_samplers covers both
        context->PSSetSamplers(entry->slot, 1, &entry->sampler);
        context->VSSetSamplers(entry->slot, 1, &entry->sampler);
        if (tracked) {
            g_d3d11_graphics.bound_samplers[entry->slot] = entry->sampler;
        }
    }
}

static void D3d11GraphicsSetScissor(PixelRect rect) {
    D3D11_RECT scissor = ToD3d11Rect(rect);
    g_d3d11_device.context->RSSetScissorRects(1, &scissor);
}

static void D3d11GraphicsDraw(u32 vertex_count, u32 first_vertex) {
    if (g_d3d11_resources->mapped_buffer_count > 0) {
        D3d11UnmapBuffers();
    }

    g_d3d11_device.context->Draw(vertex_count, first_vertex);
}

static void D3d11GraphicsDrawIndexed(u32 index_count, u32 first_index) {
    if (g_d3d11_resources->mapped_buffer_count > 0) {
        D3d11UnmapBuffers();
    }

    g_d3d11_device.context->DrawIndexed(index_count, first_index, 0);
}

static Format::Enum D3d11GraphicsFrameFormat() {
    return Format::BGRA8_UNORM;
}

static bool D3d11GraphicsIsVsynced() {
    return g_d3d11_graphics.present_interval == 1;
}

static const char* D3d11GraphicsGpuName() {
    return g_d3d11_device.gpu_name;
}

static const char* D3d11GraphicsApiName() {
    return g_d3d11_device.software ? "d3d11 warp" : "d3d11";
}

static const char* D3d11GraphicsApiTitle() {
    return "Direct3D 11";
}

GraphicsDevice g_d3d11_graphics_device = {
    .type = RENDERER_BACKEND_TYPE_D3D11,
    .swizzles_textures = false,
    .Init = D3d11GraphicsInit,
    .Shutdown = D3d11GraphicsShutdown,
    .WaitForFrame = D3d11GraphicsWaitForFrame,
    .BeginFrame = D3d11GraphicsBeginFrame,
    .EndFrame = D3d11GraphicsEndFrame,
    .AbandonFrame = D3d11GraphicsAbandonFrame,
    .ReadFrame = D3d11GraphicsReadFrame,
    .BeginDrawing = D3d11GraphicsBeginDrawing,
    .EndDrawing = D3d11GraphicsEndDrawing,
    .SetPipeline = D3d11GraphicsSetPipeline,
    .SetConstants = D3d11GraphicsSetConstants,
    .SetVertexBuffer = D3d11GraphicsSetVertexBuffer,
    .SetIndexBuffer = D3d11GraphicsSetIndexBuffer,
    .SetBindGroup = D3d11GraphicsSetBindGroup,
    .SetBindings = nullptr,
    .SetScissor = D3d11GraphicsSetScissor,
    .Draw = D3d11GraphicsDraw,
    .DrawIndexed = D3d11GraphicsDrawIndexed,
    .FrameFormat = D3d11GraphicsFrameFormat,
    .IsVsynced = D3d11GraphicsIsVsynced,
    .GpuName = D3d11GraphicsGpuName,
    .ApiName = D3d11GraphicsApiName,
    .ApiTitle = D3d11GraphicsApiTitle,
};

} // namespace kraft::r
