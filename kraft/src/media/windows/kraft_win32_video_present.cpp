#include <media/kraft_video_present.h>

#include <d3d11_1.h>
#include <dxgi1_6.h>
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

namespace kraft {

// Compiled from kraft_media_present.hlsl by the program's build, into `shaders/` under the folder it gives as --embed-dir
// clang-format is off here because it splits #embed paths apart, which then name no file
// clang-format off
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
static const u8 g_present_vs_dxbc[] = {
#embed <shaders/kraft_media_present_vs.dxbc>
};
static const u8 g_present_ps_dxbc[] = {
#embed <shaders/kraft_media_present_ps.dxbc>
};
#pragma clang diagnostic pop
// clang-format on

// Takes the swap chain's back buffer and makes the view drawn into it; returns false, with the reason logged, when it cannot
static b32 VideoPresenterCreateTargets(VideoPresenter* present) {
    HRESULT result = present->swap_chain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&present->back_buffer);
    if (SUCCEEDED(result)) {
        result = present->device->CreateRenderTargetView(present->back_buffer, nullptr, &present->back_buffer_view);
    }

    if (FAILED(result)) {
        KERROR("[present] The window has nothing to draw into: 0x%08X", (unsigned)result);
        return false;
    }

    return true;
}

// Makes the swap chain a stream needs, or keeps the one the window has when it is of the right kind
// 10-bit PQ BT.2020 when the stream and the display are both HDR; 8-bit sRGB otherwise
// Returns false, with the reason logged, when the swap chain cannot be made or put in HDR
static b32 VideoPresenterConfigure(VideoPresenter* present, b32 stream_hdr) {
    b32 wants_hdr = stream_hdr && present->options.display_hdr;
    if (present->swap_chain && present->hdr_swap_chain == wants_hdr) {
        return true;
    }

    KRAFT_MEDIA_RELEASE(present->back_buffer_view);
    KRAFT_MEDIA_RELEASE(present->back_buffer);
    KRAFT_MEDIA_RELEASE(present->swap_chain);

    IDXGIDevice* dxgi_device = nullptr;
    IDXGIAdapter* adapter = nullptr;
    IDXGIFactory2* factory = nullptr;

    HRESULT result = present->device->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgi_device);
    if (SUCCEEDED(result)) {
        result = dxgi_device->GetAdapter(&adapter);
    }

    if (SUCCEEDED(result)) {
        result = adapter->GetParent(__uuidof(IDXGIFactory2), (void**)&factory);
    }

    b32 made = false;
    if (SUCCEEDED(result)) {
        // Tearing lets a frame reach the screen at once rather than at the next refresh
        BOOL tearing = FALSE;
        IDXGIFactory5* factory5 = nullptr;
        if (SUCCEEDED(factory->QueryInterface(__uuidof(IDXGIFactory5), (void**)&factory5))) {
            factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof(tearing));
            factory5->Release();
        }

        present->swap_chain_flags = tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
        present->present_flags = tearing ? DXGI_PRESENT_ALLOW_TEARING : 0;

        HWND window_handle = glfwGetWin32Window(present->window->PlatformWindowHandle);
        DXGI_SWAP_CHAIN_DESC1 description = {};
        description.Width = (UINT)present->window->FramebufferWidth;
        description.Height = (UINT)present->window->FramebufferHeight;
        description.Format = wants_hdr ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;
        description.SampleDesc.Count = 1;
        description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        description.BufferCount = 2;
        description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        description.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        description.Flags = present->swap_chain_flags;

        result = factory->CreateSwapChainForHwnd(present->device, window_handle, &description, nullptr, nullptr, &present->swap_chain);
        if (SUCCEEDED(result)) {
            factory->MakeWindowAssociation(window_handle, DXGI_MWA_NO_ALT_ENTER);
            present->width = description.Width;
            present->height = description.Height;
            made = true;
        } else {
            KERROR("[present] No swap chain for the window: 0x%08X", (unsigned)result);
        }
    } else {
        KERROR("[present] The device's DXGI factory cannot be reached: 0x%08X", (unsigned)result);
    }

    KRAFT_MEDIA_RELEASE(factory);
    KRAFT_MEDIA_RELEASE(adapter);
    KRAFT_MEDIA_RELEASE(dxgi_device);
    if (!made) {
        return false;
    }

    if (wants_hdr) {
        // Marks the swap chain's pixels as PQ BT.2020, which is what an HDR stream decodes to
        IDXGISwapChain3* swap_chain3 = nullptr;
        UINT support = 0;
        b32 marked = false;
        if (SUCCEEDED(present->swap_chain->QueryInterface(__uuidof(IDXGISwapChain3), (void**)&swap_chain3))) {
            if (SUCCEEDED(swap_chain3->CheckColorSpaceSupport(DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020, &support)) && (support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT)) {
                marked = SUCCEEDED(swap_chain3->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020));
            }

            swap_chain3->Release();
        }

        if (!marked) {
            KERROR("[present] The window's swap chain cannot be put in HDR");
            return false;
        }
    }

    present->hdr_swap_chain = wants_hdr;
    if (!VideoPresenterCreateTargets(present)) {
        return false;
    }

    const char* kind = wants_hdr ? "10-bit PQ BT.2020, shown as it is" : (stream_hdr ? "8-bit sRGB, tone-mapped from HDR" : "8-bit sRGB, shown as it is");
    KINFO("[present] Window %ux%u, %s%s", present->width, present->height, kind, present->present_flags ? ", tearing allowed" : "");

    return true;
}

b32 VideoPresenterOpen(VideoPresenter* present, Window* window, ID3D11Device* device, ID3D11DeviceContext* context, const VideoPresenterOptions* options) {
    MemZero(present, sizeof(*present));
    present->window = window;
    present->device = device;
    present->context = context;
    present->options = *options;

    HRESULT result = device->CreateVertexShader(g_present_vs_dxbc, sizeof(g_present_vs_dxbc), nullptr, &present->vertex_shader);
    if (SUCCEEDED(result)) {
        result = device->CreatePixelShader(g_present_ps_dxbc, sizeof(g_present_ps_dxbc), nullptr, &present->pixel_shader);
    }

    if (SUCCEEDED(result)) {
        D3D11_SAMPLER_DESC sampler_description = {};
        sampler_description.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        sampler_description.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler_description.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler_description.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler_description.MaxLOD = D3D11_FLOAT32_MAX;
        result = device->CreateSamplerState(&sampler_description, &present->sampler);
    }

    if (SUCCEEDED(result)) {
        D3D11_RASTERIZER_DESC rasterizer_description = {};
        rasterizer_description.FillMode = D3D11_FILL_SOLID;
        rasterizer_description.CullMode = D3D11_CULL_NONE;
        rasterizer_description.DepthClipEnable = TRUE;
        result = device->CreateRasterizerState(&rasterizer_description, &present->rasterizer);
    }

    if (SUCCEEDED(result)) {
        D3D11_BUFFER_DESC constants_description = {};
        constants_description.ByteWidth = 48;
        constants_description.Usage = D3D11_USAGE_DEFAULT;
        constants_description.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        result = device->CreateBuffer(&constants_description, nullptr, &present->constants);
    }

    if (FAILED(result)) {
        KERROR("[present] The window's shaders could not be set up: 0x%08X", (unsigned)result);
        VideoPresenterClose(present);
        return false;
    }

    return true;
}

void VideoPresenterSetDisplayHdr(VideoPresenter* present, b32 display_hdr) {
    present->options.display_hdr = display_hdr;
}

// Writes the back buffer, what the window is about to show, to `path` as raw rows of four bytes a pixel
// BGRA8, or R10G10B10A2 when the swap chain is HDR; a failure is logged and nothing is written
static void VideoPresenterDump(VideoPresenter* present, const char* path) {
    D3D11_TEXTURE2D_DESC description = {};
    present->back_buffer->GetDesc(&description);
    description.Usage = D3D11_USAGE_STAGING;
    description.BindFlags = 0;
    description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    description.MiscFlags = 0;
    ID3D11Texture2D* staging = nullptr;

    if (FAILED(present->device->CreateTexture2D(&description, nullptr, &staging))) {
        KERROR("[present] What the window shows cannot be read back");
        return;
    }

    present->context->CopyResource(staging, present->back_buffer);

    D3D11_MAPPED_SUBRESOURCE mapped = {};
    fs::FileHandle file = {};
    if (SUCCEEDED(present->context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped))) {
        if (fs::OpenFile(String8FromCString(path), fs::FILE_OPEN_MODE_WRITE, true, &file)) {
            for (u32 y = 0; y < description.Height; y++) {
                fs::WriteFile(&file, (const u8*)mapped.pData + (u64)y * mapped.RowPitch, (u64)description.Width * 4);
            }

            fs::CloseFile(&file);

            KINFO("[present] Wrote the first frame the window shows, %ux%u %s, to %s", description.Width, description.Height, present->hdr_swap_chain ? "R10G10B10A2" : "BGRA8", path);
        } else {
            KERROR("[present] Cannot write %s", path);
        }

        present->context->Unmap(staging, 0);
    }

    staging->Release();
}

b32 VideoPresenterDraw(VideoPresenter* present, const VideoPicture* picture, b32 stream_hdr, const char* dump_path) {
    if (!VideoPresenterConfigure(present, stream_hdr)) {
        return false;
    }

    ID3D11DeviceContext* context = present->context;

    u32 window_width = (u32)present->window->FramebufferWidth;
    u32 window_height = (u32)present->window->FramebufferHeight;

    // A minimized window has no size, so there is nothing to draw
    if (window_width == 0 || window_height == 0) {
        return true;
    }

    if (window_width != present->width || window_height != present->height) {
        KRAFT_MEDIA_RELEASE(present->back_buffer_view);
        KRAFT_MEDIA_RELEASE(present->back_buffer);
        HRESULT resized = present->swap_chain->ResizeBuffers(0, window_width, window_height, DXGI_FORMAT_UNKNOWN, present->swap_chain_flags);
        if (FAILED(resized) || !VideoPresenterCreateTargets(present)) {
            KERROR("[present] The window could not be resized: 0x%08X", (unsigned)resized);
            return false;
        }

        present->width = window_width;
        present->height = window_height;
    }

    if ((picture->width & 1) || (picture->height & 1) || (picture->crop_left & 1) || (picture->crop_top & 1)) {
        KERROR("[present] A picture with an odd size or crop, which a two-plane texture cannot hold");
        return false;
    }

    if (!present->picture || present->picture_width != picture->width || present->picture_height != picture->height || present->picture_ten_bit != picture->ten_bit) {
        KRAFT_MEDIA_RELEASE(present->luma_view);
        KRAFT_MEDIA_RELEASE(present->chroma_view);
        KRAFT_MEDIA_RELEASE(present->picture);

        D3D11_TEXTURE2D_DESC description = {};
        description.Width = picture->width;
        description.Height = picture->height;
        description.MipLevels = 1;
        description.ArraySize = 1;
        description.Format = picture->ten_bit ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12;
        description.SampleDesc.Count = 1;
        description.Usage = D3D11_USAGE_DEFAULT;
        description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        HRESULT result = present->device->CreateTexture2D(&description, nullptr, &present->picture);

        // A two-plane texture is read through one view of each plane
        D3D11_SHADER_RESOURCE_VIEW_DESC view_description = {};
        view_description.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        view_description.Texture2D.MipLevels = 1;
        if (SUCCEEDED(result)) {
            view_description.Format = picture->ten_bit ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM;
            result = present->device->CreateShaderResourceView(present->picture, &view_description, &present->luma_view);
        }

        if (SUCCEEDED(result)) {
            view_description.Format = picture->ten_bit ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R8G8_UNORM;
            result = present->device->CreateShaderResourceView(present->picture, &view_description, &present->chroma_view);
        }

        if (FAILED(result)) {
            KERROR("[present] no texture to show a %ux%u picture from: 0x%08X", picture->width, picture->height, (unsigned)result);
            return false;
        }

        present->picture_width = picture->width;
        present->picture_height = picture->height;
        present->picture_ten_bit = picture->ten_bit;
    }

    D3D11_BOX visible = {picture->crop_left, picture->crop_top, 0, picture->crop_left + picture->width, picture->crop_top + picture->height, 1};
    context->CopySubresourceRegion(present->picture, 0, 0, 0, 0, picture->surfaces, picture->slice, &visible);

    // In the shader's order: how to read the video-range codes (scale, then luma and chroma offset and range), whether
    // the picture is BT.2020, whether to tone-map it, and the tone map's white and peak
    f32 constants[12] = {};
    constants[0] = picture->ten_bit ? 65535.0f / 64.0f : 255.0f;
    constants[1] = picture->ten_bit ? 64.0f : 16.0f;
    constants[2] = picture->ten_bit ? 876.0f : 219.0f;
    constants[3] = picture->ten_bit ? 512.0f : 128.0f;
    constants[4] = picture->ten_bit ? 896.0f : 224.0f;
    constants[5] = stream_hdr ? 1.0f : 0.0f;
    constants[6] = (stream_hdr && !present->hdr_swap_chain) ? 1.0f : 0.0f;
    constants[7] = present->options.white_nits;
    constants[8] = present->options.peak_nits;
    context->UpdateSubresource(present->constants, 0, nullptr, constants, 0, 0);

    // As large as fits the window, keeping its shape; the clear leaves black where it does not reach
    f32 scale_x = (f32)present->width / (f32)picture->width;
    f32 scale_y = (f32)present->height / (f32)picture->height;
    f32 scale = scale_x < scale_y ? scale_x : scale_y;
    D3D11_VIEWPORT viewport = {};
    viewport.Width = (f32)picture->width * scale;
    viewport.Height = (f32)picture->height * scale;
    viewport.TopLeftX = ((f32)present->width - viewport.Width) * 0.5f;
    viewport.TopLeftY = ((f32)present->height - viewport.Height) * 0.5f;
    viewport.MaxDepth = 1.0f;

    f32 black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    ID3D11ShaderResourceView* views[2] = {present->luma_view, present->chroma_view};
    context->ClearRenderTargetView(present->back_buffer_view, black);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(present->vertex_shader, nullptr, 0);
    context->PSSetShader(present->pixel_shader, nullptr, 0);
    context->PSSetShaderResources(0, 2, views);
    context->PSSetSamplers(0, 1, &present->sampler);
    context->PSSetConstantBuffers(0, 1, &present->constants);
    context->RSSetState(present->rasterizer);
    context->RSSetViewports(1, &viewport);
    context->OMSetRenderTargets(1, &present->back_buffer_view, nullptr);
    context->Draw(3, 0);

    ID3D11ShaderResourceView* no_views[2] = {};
    ID3D11RenderTargetView* no_target = nullptr;
    context->PSSetShaderResources(0, 2, no_views);
    context->OMSetRenderTargets(1, &no_target, nullptr);

    if (dump_path) {
        VideoPresenterDump(present, dump_path);
    }

    HRESULT result = present->swap_chain->Present(0, present->present_flags);
    if (FAILED(result)) {
        KERROR("[present] The frame could not be shown: 0x%08X", (unsigned)result);
        return false;
    }

    return true;
}

void VideoPresenterClose(VideoPresenter* present) {
    KRAFT_MEDIA_RELEASE(present->constants);
    KRAFT_MEDIA_RELEASE(present->rasterizer);
    KRAFT_MEDIA_RELEASE(present->sampler);
    KRAFT_MEDIA_RELEASE(present->pixel_shader);
    KRAFT_MEDIA_RELEASE(present->vertex_shader);
    KRAFT_MEDIA_RELEASE(present->luma_view);
    KRAFT_MEDIA_RELEASE(present->chroma_view);
    KRAFT_MEDIA_RELEASE(present->picture);
    KRAFT_MEDIA_RELEASE(present->back_buffer_view);
    KRAFT_MEDIA_RELEASE(present->back_buffer);
    KRAFT_MEDIA_RELEASE(present->swap_chain);

    present->window = nullptr;
}

} // namespace kraft
