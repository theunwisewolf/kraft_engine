#pragma once

#include <core/kraft_core_includes.h>
#include <platform/kraft_platform.h>
#include <platform/kraft_filesystem.h>
#include <platform/kraft_threading.h>
#include <platform/kraft_window.h>

#include <math.h>

#define KRAFT_MEDIA_RELEASE(pointer)                                                                                                                                                                   \
    do {                                                                                                                                                                                               \
        if (pointer) {                                                                                                                                                                                 \
            (pointer)->Release();                                                                                                                                                                      \
            (pointer) = nullptr;                                                                                                                                                                       \
        }                                                                                                                                                                                              \
    } while (0)

#if defined(KRAFT_PLATFORM_WINDOWS)
struct ID3D11Device;
struct ID3D11DeviceContext;
namespace kraft {
typedef ID3D11Device MediaDevice;
typedef ID3D11DeviceContext MediaContext;
} // namespace kraft
#else
namespace kraft {
struct MediaDevice;
struct MediaContext;
} // namespace kraft
#endif

namespace kraft {

// Creates a device on GPU `adapter_index`, safe to use from several threads (the hardware encoder uses its own)
// To capture a display, pass the GPU that drives it (ScreenOutput::adapter_index); with two GPUs, that may not be the
// one the game renders on
// The Mac ignores `adapter_index` and uses its default GPU
b32 MediaCreateDevice(u32 adapter_index, MediaDevice** out_device, MediaContext** out_context);
void MediaReleaseDevice(MediaDevice* device, MediaContext* context);

} // namespace kraft
