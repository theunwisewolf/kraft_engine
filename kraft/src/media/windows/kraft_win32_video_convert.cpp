#include <media/kraft_video_convert.h>

#include <d3d11_1.h>

namespace kraft {

// Compiled from kraft_media_convert.hlsl by the program's build, into `shaders/` under the folder it gives as --embed-dir
// clang-format is off here because it splits #embed paths apart, which then name no file
// clang-format off
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
static const u8 g_convert_vs_dxbc[] = {
#embed <shaders/kraft_media_convert_vs.dxbc>
};
static const u8 g_convert_scrgb_to_pq_ps_dxbc[] = {
#embed <shaders/kraft_media_scrgb_to_pq_ps.dxbc>
};
static const u8 g_convert_motion_ps_dxbc[] = {
#embed <shaders/kraft_media_motion_ps.dxbc>
};
static const u8 g_convert_scale_ps_dxbc[] = {
#embed <shaders/kraft_media_scale_ps.dxbc>
};
static const u8 g_convert_scale_to_pq_ps_dxbc[] = {
#embed <shaders/kraft_media_scale_to_pq_ps.dxbc>
};
#pragma clang diagnostic pop
// clang-format on

b32 VideoConvertCreate(VideoConvert* convert, ID3D11Device* device, ID3D11DeviceContext* context, u32 width, u32 height, ScreenPixelFormat source_format, u32 target_width, u32 target_height) {
    MemZero(convert, sizeof(*convert));
    convert->device = device;
    convert->context = context;
    convert->source_width = width;
    convert->source_height = height;
    convert->width = target_width > 0 && target_width <= width ? target_width : width;
    convert->height = target_height > 0 && target_height <= height ? target_height : height;
    convert->hdr = source_format == SCREEN_PIXEL_FORMAT_RGBA16_FLOAT;
    convert->scaled = convert->width != width || convert->height != height;

    D3D11_TEXTURE2D_DESC target_description = {};
    target_description.Width = convert->width;
    target_description.Height = convert->height;
    target_description.MipLevels = 1;
    target_description.ArraySize = 1;
    target_description.Format = convert->hdr ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;
    target_description.SampleDesc.Count = 1;
    target_description.Usage = D3D11_USAGE_DEFAULT;
    target_description.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    HRESULT result = device->CreateTexture2D(&target_description, nullptr, &convert->target);
    if (FAILED(result)) {
        KERROR("[convert] No %ux%u target texture: 0x%08X", convert->width, convert->height, (unsigned)result);
        return false;
    }

    // An SDR capture of the target's size is copied as it is, so it needs nothing more
    if (!convert->hdr && !convert->scaled) {
        return true;
    }

    const u8* pixel_code = g_convert_scrgb_to_pq_ps_dxbc;
    u64 pixel_code_size = sizeof(g_convert_scrgb_to_pq_ps_dxbc);
    if (convert->scaled) {
        pixel_code = convert->hdr ? g_convert_scale_to_pq_ps_dxbc : g_convert_scale_ps_dxbc;
        pixel_code_size = convert->hdr ? sizeof(g_convert_scale_to_pq_ps_dxbc) : sizeof(g_convert_scale_ps_dxbc);
    }

    result = device->CreateRenderTargetView(convert->target, nullptr, &convert->target_view);
    if (SUCCEEDED(result)) {
        result = device->CreateVertexShader(g_convert_vs_dxbc, sizeof(g_convert_vs_dxbc), nullptr, &convert->vertex_shader);
    }

    if (SUCCEEDED(result)) {
        result = device->CreatePixelShader(pixel_code, pixel_code_size, nullptr, &convert->pixel_shader);
    }

    if (SUCCEEDED(result)) {
        D3D11_RASTERIZER_DESC rasterizer_description = {};
        rasterizer_description.FillMode = D3D11_FILL_SOLID;
        rasterizer_description.CullMode = D3D11_CULL_NONE;
        rasterizer_description.DepthClipEnable = TRUE;
        result = device->CreateRasterizerState(&rasterizer_description, &convert->rasterizer);
    }

    if (SUCCEEDED(result) && convert->scaled) {
        D3D11_SAMPLER_DESC sampler_description = {};
        sampler_description.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sampler_description.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler_description.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler_description.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler_description.MaxLOD = D3D11_FLOAT32_MAX;
        result = device->CreateSamplerState(&sampler_description, &convert->sampler);
    }

    if (SUCCEEDED(result) && convert->scaled) {
        // Samples along each axis: as many as capture pixels fall on one target pixel along it, from one to four
        f32 ratio_x = (f32)width / (f32)convert->width;
        f32 ratio_y = (f32)height / (f32)convert->height;
        f32 taps_x = ceilf(ratio_x) < 1.0f ? 1.0f : (ceilf(ratio_x) > 4.0f ? 4.0f : ceilf(ratio_x));
        f32 taps_y = ceilf(ratio_y) < 1.0f ? 1.0f : (ceilf(ratio_y) > 4.0f ? 4.0f : ceilf(ratio_y));
        f32 constants[8] = {(f32)width, (f32)height, ratio_x, ratio_y, taps_x, taps_y, 0.0f, 0.0f};
        D3D11_BUFFER_DESC constants_description = {};
        constants_description.ByteWidth = sizeof(constants);
        constants_description.Usage = D3D11_USAGE_IMMUTABLE;
        constants_description.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA constants_data = {};
        constants_data.pSysMem = constants;
        result = device->CreateBuffer(&constants_description, &constants_data, &convert->scale_constants);
    }

    if (FAILED(result)) {
        KERROR("[convert] The %s pass could not be set up: 0x%08X", convert->scaled ? "scaling" : "PQ", (unsigned)result);
        VideoConvertDestroy(convert);
        return false;
    }

    if (convert->scaled) {
        KINFO("[convert] %ux%u is made %ux%u", width, height, convert->width, convert->height);
    }

    return true;
}

b32 VideoConvertRun(VideoConvert* convert, ID3D11Texture2D* source) {
    ID3D11DeviceContext* context = convert->context;
    if (!convert->hdr && !convert->scaled) {
        context->CopyResource(convert->target, source);
        return true;
    }

    // A texture Windows hands over can usually be read by a shader as it is; one that cannot is copied first
    D3D11_TEXTURE2D_DESC source_description = {};
    source->GetDesc(&source_description);
    b32 readable_in_place = (source_description.BindFlags & D3D11_BIND_SHADER_RESOURCE) != 0;
    if (!convert->reported_path) {
        KINFO("[convert] The captured texture is %s", readable_in_place ? "read where it is" : "copied before the shader reads it");
        convert->reported_path = true;
    }

    ID3D11ShaderResourceView* source_view = nullptr;
    if (readable_in_place) {
        HRESULT result = convert->device->CreateShaderResourceView(source, nullptr, &source_view);
        if (FAILED(result)) {
            KERROR("[convert] the captured texture has no view: 0x%08X", (unsigned)result);
            return false;
        }
    } else {
        if (!convert->source_copy) {
            D3D11_TEXTURE2D_DESC copy_description = source_description;
            copy_description.Usage = D3D11_USAGE_DEFAULT;
            copy_description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            copy_description.CPUAccessFlags = 0;
            copy_description.MiscFlags = 0;
            HRESULT result = convert->device->CreateTexture2D(&copy_description, nullptr, &convert->source_copy);
            if (SUCCEEDED(result)) {
                result = convert->device->CreateShaderResourceView(convert->source_copy, nullptr, &convert->source_copy_view);
            }
            if (FAILED(result)) {
                KERROR("[convert] No texture to copy the capture into: 0x%08X", (unsigned)result);
                return false;
            }
        }
        context->CopyResource(convert->source_copy, source);
        source_view = convert->source_copy_view;
        source_view->AddRef();
    }

    D3D11_VIEWPORT viewport = {};
    viewport.Width = (f32)convert->width;
    viewport.Height = (f32)convert->height;
    viewport.MaxDepth = 1.0f;

    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(convert->vertex_shader, nullptr, 0);
    context->PSSetShader(convert->pixel_shader, nullptr, 0);
    context->PSSetShaderResources(0, 1, &source_view);
    if (convert->scaled) {
        context->PSSetSamplers(0, 1, &convert->sampler);
        context->PSSetConstantBuffers(1, 1, &convert->scale_constants);
    }
    context->RSSetState(convert->rasterizer);
    context->RSSetViewports(1, &viewport);
    context->OMSetRenderTargets(1, &convert->target_view, nullptr);
    context->Draw(3, 0);

    // Unbound again, so neither the capture nor the encoder finds its texture still in use
    ID3D11ShaderResourceView* no_view = nullptr;
    ID3D11RenderTargetView* no_target = nullptr;
    context->PSSetShaderResources(0, 1, &no_view);
    context->OMSetRenderTargets(1, &no_target, nullptr);
    source_view->Release();

    return true;
}

void VideoConvertDestroy(VideoConvert* convert) {
    KRAFT_MEDIA_RELEASE(convert->source_copy_view);
    KRAFT_MEDIA_RELEASE(convert->source_copy);
    KRAFT_MEDIA_RELEASE(convert->scale_constants);
    KRAFT_MEDIA_RELEASE(convert->sampler);
    KRAFT_MEDIA_RELEASE(convert->rasterizer);
    KRAFT_MEDIA_RELEASE(convert->pixel_shader);
    KRAFT_MEDIA_RELEASE(convert->vertex_shader);
    KRAFT_MEDIA_RELEASE(convert->target_view);
    KRAFT_MEDIA_RELEASE(convert->target);
}

b32 VideoTestMotionCreate(VideoTestMotion* generator, ID3D11Device* device, ID3D11DeviceContext* context, u32 width, u32 height) {
    MemZero(generator, sizeof(*generator));
    generator->context = context;
    generator->width = width;
    generator->height = height;

    D3D11_TEXTURE2D_DESC texture_description = {};
    texture_description.Width = width;
    texture_description.Height = height;
    texture_description.MipLevels = 1;
    texture_description.ArraySize = 1;
    texture_description.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    texture_description.SampleDesc.Count = 1;
    texture_description.Usage = D3D11_USAGE_DEFAULT;
    texture_description.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

    HRESULT result = device->CreateTexture2D(&texture_description, nullptr, &generator->texture);
    if (SUCCEEDED(result)) {
        result = device->CreateRenderTargetView(generator->texture, nullptr, &generator->texture_view);
    }

    if (SUCCEEDED(result)) {
        result = device->CreateVertexShader(g_convert_vs_dxbc, sizeof(g_convert_vs_dxbc), nullptr, &generator->vertex_shader);
    }

    if (SUCCEEDED(result)) {
        result = device->CreatePixelShader(g_convert_motion_ps_dxbc, sizeof(g_convert_motion_ps_dxbc), nullptr, &generator->motion_shader);
    }

    if (SUCCEEDED(result)) {
        D3D11_RASTERIZER_DESC rasterizer_description = {};
        rasterizer_description.FillMode = D3D11_FILL_SOLID;
        rasterizer_description.CullMode = D3D11_CULL_NONE;
        rasterizer_description.DepthClipEnable = TRUE;
        result = device->CreateRasterizerState(&rasterizer_description, &generator->rasterizer);
    }

    if (SUCCEEDED(result)) {
        D3D11_BUFFER_DESC constants_description = {};
        constants_description.ByteWidth = 16;
        constants_description.Usage = D3D11_USAGE_DEFAULT;
        constants_description.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        result = device->CreateBuffer(&constants_description, nullptr, &generator->constants);
    }

    if (FAILED(result)) {
        KERROR("[generator] The moving test picture could not be set up: 0x%08X", (unsigned)result);
        VideoTestMotionDestroy(generator);
        return false;
    }

    return true;
}

void VideoTestMotionRender(VideoTestMotion* generator, u32 frame_index) {
    ID3D11DeviceContext* context = generator->context;
    f32 constants[4] = {(f32)frame_index, 0.0f, 0.0f, 0.0f};
    context->UpdateSubresource(generator->constants, 0, nullptr, constants, 0, 0);

    D3D11_VIEWPORT viewport = {};
    viewport.Width = (f32)generator->width;
    viewport.Height = (f32)generator->height;
    viewport.MaxDepth = 1.0f;

    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(generator->vertex_shader, nullptr, 0);
    context->PSSetShader(generator->motion_shader, nullptr, 0);
    context->PSSetConstantBuffers(0, 1, &generator->constants);
    context->RSSetState(generator->rasterizer);
    context->RSSetViewports(1, &viewport);
    context->OMSetRenderTargets(1, &generator->texture_view, nullptr);
    context->Draw(3, 0);

    ID3D11RenderTargetView* no_target = nullptr;
    context->OMSetRenderTargets(1, &no_target, nullptr);
}

void VideoTestMotionDestroy(VideoTestMotion* generator) {
    KRAFT_MEDIA_RELEASE(generator->constants);
    KRAFT_MEDIA_RELEASE(generator->rasterizer);
    KRAFT_MEDIA_RELEASE(generator->motion_shader);
    KRAFT_MEDIA_RELEASE(generator->vertex_shader);
    KRAFT_MEDIA_RELEASE(generator->texture_view);
    KRAFT_MEDIA_RELEASE(generator->texture);
}

// Black, mid grey, white at 80, 203 and 1000 nits, then BT.709 red, green and blue
// scRGB's 1.0 is 80 nits, so 2.5375 is the 203 nits HDR video puts white at, and 12.5 is 1000 nits
const f32 g_video_test_pattern_bars_scrgb[KRAFT_VIDEO_TEST_PATTERN_BARS][3] = {
    {0.0f, 0.0f, 0.0f},
    {0.18f, 0.18f, 0.18f},
    {1.0f, 1.0f, 1.0f},
    {2.5375f, 2.5375f, 2.5375f},
    {12.5f, 12.5f, 12.5f},
    {1.0f, 0.0f, 0.0f},
    {0.0f, 1.0f, 0.0f},
    {0.0f, 0.0f, 1.0f},
};

// Converts a float to half precision, for the finite values a test pattern holds
// Too large becomes infinity and too small becomes zero
static u16 HalfFromFloat(f32 value) {
    u32 bits;
    MemCpy(&bits, &value, sizeof(bits));
    u32 sign = (bits >> 16) & 0x8000u;
    i32 exponent = (i32)((bits >> 23) & 0xFFu) - 127 + 15;
    u32 mantissa = bits & 0x7FFFFFu;

    if (exponent <= 0) {
        return (u16)sign;
    }

    if (exponent >= 31) {
        return (u16)(sign | 0x7C00u);
    }

    u32 half = sign | ((u32)exponent << 10) | (mantissa >> 13);
    if (mantissa & 0x1000u) {
        half++;
    }

    return (u16)half;
}

ID3D11Texture2D* VideoTestPatternCreate(ArenaAllocator* scratch, ID3D11Device* device, u32 width, u32 height) {
    u16* pixels = ArenaPushArrayNoZero(scratch, u16, (u64)width * height * 4);
    u16 bars[KRAFT_VIDEO_TEST_PATTERN_BARS][4];
    for (u32 bar = 0; bar < KRAFT_VIDEO_TEST_PATTERN_BARS; bar++) {
        bars[bar][0] = HalfFromFloat(g_video_test_pattern_bars_scrgb[bar][0]);
        bars[bar][1] = HalfFromFloat(g_video_test_pattern_bars_scrgb[bar][1]);
        bars[bar][2] = HalfFromFloat(g_video_test_pattern_bars_scrgb[bar][2]);
        bars[bar][3] = HalfFromFloat(1.0f);
    }

    for (u32 y = 0; y < height; y++) {
        u16* row = pixels + (u64)y * width * 4;
        for (u32 x = 0; x < width; x++) {
            u32 bar = x * KRAFT_VIDEO_TEST_PATTERN_BARS / width;
            MemCpy(row + (u64)x * 4, bars[bar], sizeof(bars[bar]));
        }
    }

    D3D11_TEXTURE2D_DESC description = {};
    description.Width = width;
    description.Height = height;
    description.MipLevels = 1;
    description.ArraySize = 1;
    description.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    description.SampleDesc.Count = 1;
    description.Usage = D3D11_USAGE_IMMUTABLE;
    description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data = {};
    data.pSysMem = pixels;
    data.SysMemPitch = width * 4 * sizeof(u16);

    ID3D11Texture2D* texture = nullptr;
    HRESULT result = device->CreateTexture2D(&description, &data, &texture);
    if (FAILED(result)) {
        KERROR("[pattern] No %ux%u pattern texture: 0x%08X", width, height, (unsigned)result);
        return nullptr;
    }

    return texture;
}

} // namespace kraft
