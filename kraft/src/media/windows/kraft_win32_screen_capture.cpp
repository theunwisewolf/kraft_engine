#include <media/kraft_screen_capture.h>

#include <d3d11_4.h>
#include <dxgi1_6.h>

namespace kraft {

// Makes the process aware of each monitor's scale, once; Windows refuses to duplicate a display in its own format otherwise
static void CaptureBecomeDpiAware() {
    static b32 done = false;
    if (!done) {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        done = true;
    }
}

const char* ScreenPixelFormatName(ScreenPixelFormat format) {
    switch (format) {
    case SCREEN_PIXEL_FORMAT_BGRA8:        return "BGRA8";
    case SCREEN_PIXEL_FORMAT_RGBA16_FLOAT: return "RGBA16F";
    default:                               return "none";
    }
}

u32 ScreenListOutputs(ScreenOutput* outputs, u32 capacity) {
    CaptureBecomeDpiAware();

    IDXGIFactory1* factory = nullptr;
    HRESULT result = CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory);
    if (FAILED(result)) {
        KERROR("[capture] CreateDXGIFactory1 failed: 0x%08X", (unsigned)result);
        return 0;
    }

    u32 count = 0;
    IDXGIAdapter1* adapter = nullptr;
    for (u32 adapter_index = 0; factory->EnumAdapters1(adapter_index, &adapter) != DXGI_ERROR_NOT_FOUND; adapter_index++) {
        DXGI_ADAPTER_DESC1 adapter_description = {};
        adapter->GetDesc1(&adapter_description);

        IDXGIOutput* output = nullptr;
        for (u32 output_index = 0; adapter->EnumOutputs(output_index, &output) != DXGI_ERROR_NOT_FOUND; output_index++) {
            IDXGIOutput6* output6 = nullptr;
            DXGI_OUTPUT_DESC1 description = {};
            if (SUCCEEDED(output->QueryInterface(__uuidof(IDXGIOutput6), (void**)&output6)) && SUCCEEDED(output6->GetDesc1(&description)) && description.AttachedToDesktop && count < capacity) {
                ScreenOutput* entry = &outputs[count++];
                MemZero(entry, sizeof(*entry));
                entry->adapter_index = adapter_index;
                entry->output_index = output_index;
                TempArena scratch = ScratchBegin(nullptr, 0);
                StringCopyToBuffer(String8FromWide(scratch.arena, adapter_description.Description), entry->adapter_name, sizeof(entry->adapter_name));
                StringCopyToBuffer(String8FromWide(scratch.arena, description.DeviceName), entry->output_name, sizeof(entry->output_name));
                ScratchEnd(scratch);
                entry->x = description.DesktopCoordinates.left;
                entry->y = description.DesktopCoordinates.top;
                entry->width = (u32)(description.DesktopCoordinates.right - description.DesktopCoordinates.left);
                entry->height = (u32)(description.DesktopCoordinates.bottom - description.DesktopCoordinates.top);
                entry->bits_per_color = description.BitsPerColor;
                entry->hdr = description.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
                entry->min_luminance = description.MinLuminance;
                entry->max_luminance = description.MaxLuminance;
                entry->max_full_frame_luminance = description.MaxFullFrameLuminance;
                // The primary display is the one at the desktop's origin
                entry->primary = entry->x == 0 && entry->y == 0;
            }
            KRAFT_MEDIA_RELEASE(output6);
            KRAFT_MEDIA_RELEASE(output);
        }
        KRAFT_MEDIA_RELEASE(adapter);
    }

    KRAFT_MEDIA_RELEASE(factory);
    return count;
}

b32 MediaCreateDevice(u32 adapter_index, ID3D11Device** out_device, ID3D11DeviceContext** out_context) {
    *out_device = nullptr;
    *out_context = nullptr;

    IDXGIFactory1* factory = nullptr;
    IDXGIAdapter1* adapter = nullptr;
    HRESULT result = CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory);
    if (SUCCEEDED(result)) {
        result = factory->EnumAdapters1(adapter_index, &adapter);
    }

    if (SUCCEEDED(result)) {
        D3D_FEATURE_LEVEL wanted_levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
        D3D_FEATURE_LEVEL level = {};
        result = D3D11CreateDevice(
            adapter,
            D3D_DRIVER_TYPE_UNKNOWN,
            nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
            wanted_levels,
            ARRAYSIZE(wanted_levels),
            D3D11_SDK_VERSION,
            out_device,
            &level,
            out_context
        );
    }

    if (SUCCEEDED(result)) {
        ID3D11Multithread* multithread = nullptr;
        if (SUCCEEDED((*out_context)->QueryInterface(__uuidof(ID3D11Multithread), (void**)&multithread))) {
            multithread->SetMultithreadProtected(TRUE);
            multithread->Release();
        }
    } else {
        KERROR("[capture] no Direct3D 11 device on adapter %u: 0x%08X", adapter_index, (unsigned)result);
    }

    KRAFT_MEDIA_RELEASE(adapter);
    KRAFT_MEDIA_RELEASE(factory);

    return SUCCEEDED(result);
}

void MediaReleaseDevice(MediaDevice* device, MediaContext* context) {
    KRAFT_MEDIA_RELEASE(context);
    KRAFT_MEDIA_RELEASE(device);
}

// Windows asks no permission to capture the screen
b32 ScreenCaptureAllowed(b32 ask) {
    return true;
}

// Copies the display through GDI, shrinking it with StretchBlt's halftone mode, which averages the pixels it drops
b32 ScreenThumbnail(const ScreenOutput* output, u32 max_width, u32 max_height, u8* out_rgba, u32* out_width, u32* out_height) {
    CaptureBecomeDpiAware();
    if (output->width == 0 || output->height == 0 || max_width == 0 || max_height == 0) {
        return false;
    }

    f64 scale = (f64)max_width / (f64)output->width;
    if ((f64)max_height / (f64)output->height < scale) {
        scale = (f64)max_height / (f64)output->height;
    }

    if (scale > 1.0) {
        scale = 1.0;
    }

    u32 width = (u32)((f64)output->width * scale + 0.5);
    u32 height = (u32)((f64)output->height * scale + 0.5);
    width = width > 0 ? width : 1;
    height = height > 0 ? height : 1;

    HDC screen = GetDC(nullptr);
    if (!screen) {
        return false;
    }

    HDC memory = CreateCompatibleDC(screen);
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = (LONG)width;
    info.bmiHeader.biHeight = -(LONG)height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = memory ? CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    b32 copied = false;
    if (bitmap && bits) {
        HGDIOBJ before = SelectObject(memory, bitmap);
        SetStretchBltMode(memory, HALFTONE);
        SetBrushOrgEx(memory, 0, 0, nullptr);
        copied = StretchBlt(memory, 0, 0, (int)width, (int)height, screen, output->x, output->y, (int)output->width, (int)output->height, SRCCOPY) != 0;
        GdiFlush();
        if (copied) {
            const u8* source = (const u8*)bits;
            for (u64 index = 0; index < (u64)width * height; index++) {
                out_rgba[index * 4 + 0] = source[index * 4 + 2];
                out_rgba[index * 4 + 1] = source[index * 4 + 1];
                out_rgba[index * 4 + 2] = source[index * 4 + 0];
                out_rgba[index * 4 + 3] = 255;
            }
        }
        SelectObject(memory, before);
    }

    if (bitmap) {
        DeleteObject(bitmap);
    }

    if (memory) {
        DeleteDC(memory);
    }

    ReleaseDC(nullptr, screen);
    if (!copied) {
        return false;
    }

    *out_width = width;
    *out_height = height;

    return true;
}

b32 ScreenCaptureOpen(ScreenCapture* capture, const ScreenOutput* output, ID3D11Device* device, u32 width, u32 height) {
    CaptureBecomeDpiAware();
    MemZero(capture, sizeof(*capture));
    capture->output = *output;
    capture->device = device;

    LARGE_INTEGER frequency = {};
    QueryPerformanceFrequency(&frequency);
    capture->seconds_per_tick = 1.0 / (f64)frequency.QuadPart;

    IDXGIFactory1* factory = nullptr;
    IDXGIAdapter1* adapter = nullptr;
    IDXGIOutput* dxgi_output = nullptr;
    IDXGIOutput5* output5 = nullptr;
    b32 opened = false;

    do {
        HRESULT result = CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory);
        if (FAILED(result)) {
            KERROR("[capture] CreateDXGIFactory1 failed: 0x%08X", (unsigned)result);
            break;
        }

        if (FAILED(factory->EnumAdapters1(output->adapter_index, &adapter)) || FAILED(adapter->EnumOutputs(output->output_index, &dxgi_output))) {
            KERROR("[capture] %s on %s is no longer there", output->output_name, output->adapter_name);
            break;
        }

        result = dxgi_output->QueryInterface(__uuidof(IDXGIOutput5), (void**)&output5);
        if (FAILED(result)) {
            KERROR("[capture] Windows has no IDXGIOutput5: 0x%08X", (unsigned)result);
            break;
        }

        // An HDR desktop comes as 16-bit float scRGB; asking for 8 bits there would have Windows tone-map it
        DXGI_FORMAT formats[2];
        u32 format_count = 0;
        if (output->hdr) {
            formats[format_count++] = DXGI_FORMAT_R16G16B16A16_FLOAT;
        }

        formats[format_count++] = DXGI_FORMAT_B8G8R8A8_UNORM;
        result = output5->DuplicateOutput1(capture->device, 0, format_count, formats, &capture->duplication);
        if (FAILED(result)) {
            KERROR("[capture] DuplicateOutput1 on %s failed: 0x%08X", output->output_name, (unsigned)result);
            break;
        }

        DXGI_OUTDUPL_DESC description = {};
        capture->duplication->GetDesc(&description);
        capture->width = description.ModeDesc.Width;
        capture->height = description.ModeDesc.Height;
        if (description.ModeDesc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) {
            capture->pixel_format = SCREEN_PIXEL_FORMAT_RGBA16_FLOAT;
        } else if (description.ModeDesc.Format == DXGI_FORMAT_B8G8R8A8_UNORM) {
            capture->pixel_format = SCREEN_PIXEL_FORMAT_BGRA8;
        } else {
            KERROR("[capture] %s is duplicated in a format kraft does not read: %u", output->output_name, (unsigned)description.ModeDesc.Format);
            break;
        }

        opened = true;
    } while (0);

    KRAFT_MEDIA_RELEASE(output5);
    KRAFT_MEDIA_RELEASE(dxgi_output);
    KRAFT_MEDIA_RELEASE(adapter);
    KRAFT_MEDIA_RELEASE(factory);
    if (!opened) {
        ScreenCaptureClose(capture);
    }

    return opened;
}

ScreenCaptureStatus ScreenCaptureAcquire(ScreenCapture* capture, u32 timeout_milliseconds, ScreenFrame* out_frame) {
    MemZero(out_frame, sizeof(*out_frame));
    if (capture->holds_frame) {
        ScreenCaptureRelease(capture);
    }

    DXGI_OUTDUPL_FRAME_INFO info = {};
    IDXGIResource* resource = nullptr;
    HRESULT result = capture->duplication->AcquireNextFrame(timeout_milliseconds, &info, &resource);
    if (result == DXGI_ERROR_WAIT_TIMEOUT) {
        return SCREEN_CAPTURE_TIMEOUT;
    }

    if (result == DXGI_ERROR_ACCESS_LOST) {
        return SCREEN_CAPTURE_LOST;
    }

    if (FAILED(result)) {
        KERROR("[capture] AcquireNextFrame failed: 0x%08X", (unsigned)result);
        return SCREEN_CAPTURE_FAILED;
    }

    capture->holds_frame = true;
    out_frame->acquired_seconds = Platform::GetAbsoluteTime();

    result = resource->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&capture->frame_texture);
    KRAFT_MEDIA_RELEASE(resource);
    if (FAILED(result)) {
        KERROR("[capture] Frame is not a texture: 0x%08X", (unsigned)result);
        ScreenCaptureRelease(capture);

        return SCREEN_CAPTURE_FAILED;
    }

    out_frame->texture = capture->frame_texture;
    out_frame->present_seconds = (f64)info.LastPresentTime.QuadPart * capture->seconds_per_tick;
    out_frame->accumulated_frames = info.AccumulatedFrames;

    return SCREEN_CAPTURE_FRAME;
}

void ScreenCaptureRelease(ScreenCapture* capture) {
    KRAFT_MEDIA_RELEASE(capture->frame_texture);
    if (capture->holds_frame) {
        capture->duplication->ReleaseFrame();
        capture->holds_frame = false;
    }
}

void ScreenCaptureClose(ScreenCapture* capture) {
    if (capture->duplication) {
        ScreenCaptureRelease(capture);
    }

    KRAFT_MEDIA_RELEASE(capture->duplication);
    capture->device = nullptr;
}

} // namespace kraft
