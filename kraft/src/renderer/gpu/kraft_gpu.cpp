// Shared by the 2D and 3D renderers
#pragma once

#include <renderer/gpu/kraft_gpu.h>

namespace kraft {

#if defined(KRAFT_PLATFORM_WINDOWS)
// Windows, DXGI and Vulkan all identify a GPU by its LUID
#define KRAFT_GPU_LUID_SIZE 8

// Finds the GPU the window's monitor is connected to
// Uses the display config APIs because enumerating DXGI's outputs first made vkCreateInstance crash on a machine with both an AMD and an NVIDIA GPU
// Falls back to the nearest monitor if the window isn't on one
// Returns false if no active display matches
static bool FindDisplayGpuLuid(Window* window, u8 out_luid[KRAFT_GPU_LUID_SIZE]) {
    HWND           window_handle = glfwGetWin32Window(window->PlatformWindowHandle);
    MONITORINFOEXW monitor_info = {};
    monitor_info.cbSize = sizeof(monitor_info);
    if (!GetMonitorInfoW(MonitorFromWindow(window_handle, MONITOR_DEFAULTTONEAREST), &monitor_info)) {
        return false;
    }

    UINT32 path_count = 0;
    UINT32 mode_count = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count) != ERROR_SUCCESS) {
        return false;
    }

    TempArena                scratch = ScratchBegin(nullptr, 0);
    DISPLAYCONFIG_PATH_INFO* paths = ArenaPushArray(scratch.arena, DISPLAYCONFIG_PATH_INFO, path_count);
    DISPLAYCONFIG_MODE_INFO* modes = ArenaPushArray(scratch.arena, DISPLAYCONFIG_MODE_INFO, mode_count);
    bool                     found = false;
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths, &mode_count, modes, nullptr) == ERROR_SUCCESS) {
        for (u32 i = 0; i < path_count && !found; i++) {
            // GDI device name, to match against monitor_info.szDevice
            DISPLAYCONFIG_SOURCE_DEVICE_NAME source_name = {};
            source_name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            source_name.header.size = sizeof(source_name);
            source_name.header.adapterId = paths[i].sourceInfo.adapterId;
            source_name.header.id = paths[i].sourceInfo.id;
            if (DisplayConfigGetDeviceInfo(&source_name.header) == ERROR_SUCCESS && wcscmp(source_name.viewGdiDeviceName, monitor_info.szDevice) == 0) {
                MemCpy(out_luid, &paths[i].sourceInfo.adapterId, KRAFT_GPU_LUID_SIZE);
                found = true;
            }
        }
    }

    ScratchEnd(scratch);
    return found;
}
#endif

void CopyFrameRowsToRgba(u8* out_pixels, const u8* rows, u64 row_pitch, u32 width, u32 height, b32 bgra) {
    u32 red = bgra ? 2 : 0;
    u32 blue = bgra ? 0 : 2;
    for (u32 row = 0; row < height; row++) {
        const u8* source = rows + row * row_pitch;
        u8*       destination = out_pixels + (u64)row * width * 4;
        for (u32 column = 0; column < width; column++) {
            destination[column * 4] = source[column * 4 + red];
            destination[column * 4 + 1] = source[column * 4 + 1];
            destination[column * 4 + 2] = source[column * 4 + blue];
            destination[column * 4 + 3] = 255;
        }
    }
}

void FrameCaptureAsk(FrameCapture* capture) {
    FrameCaptureFree(capture);
    capture->asked = true;
}

b32 FrameCaptureWanted(const FrameCapture* capture) {
    return capture->asked && !capture->drawn;
}

u8* FrameCaptureAllocate(FrameCapture* capture, u32 width, u32 height) {
    if (capture->pixels) {
        Free(capture->pixels, (u64)capture->width * capture->height * 4, MEMORY_TAG_RENDERER);
    }

    capture->pixels = (u8*)Malloc((u64)width * height * 4, MEMORY_TAG_RENDERER);
    capture->width = width;
    capture->height = height;
    return capture->pixels;
}

void FrameCaptureDrawn(FrameCapture* capture) {
    capture->drawn = true;
}

FrameCaptureStatus FrameCaptureTake(FrameCapture* capture, u8** out_pixels, u32* out_width, u32* out_height) {
    if (!capture->asked) {
        return FRAME_CAPTURE_FAILED;
    }

    if (!capture->drawn) {
        return FRAME_CAPTURE_WAITING;
    }

    capture->asked = false;
    if (!capture->pixels) {
        return FRAME_CAPTURE_FAILED;
    }

    *out_pixels = capture->pixels;
    *out_width = capture->width;
    *out_height = capture->height;
    return FRAME_CAPTURE_TAKEN;
}

void FrameCaptureFree(FrameCapture* capture) {
    if (capture->pixels) {
        Free(capture->pixels, (u64)capture->width * capture->height * 4, MEMORY_TAG_RENDERER);
    }

    *capture = {};
}

} // namespace kraft
