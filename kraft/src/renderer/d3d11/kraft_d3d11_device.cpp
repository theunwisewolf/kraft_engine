#pragma once

#include <d3d11_1.h>
#include <dxgi1_6.h>
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

#include <renderer/gpu/kraft_gpu.h>
#include <renderer/kraft_graphics_device.h>
#include <renderer/kraft_resource_manager.h>

namespace kraft::r {

#define KRAFT_D3D11_CHECK(x)                                                                                                                                                                           \
    do {                                                                                                                                                                                               \
        HRESULT _hr = (x);                                                                                                                                                                             \
        if (FAILED(_hr)) {                                                                                                                                                                             \
            KERROR("[d3d11] %s failed: 0x%08X (%s:%d)", #x, (unsigned)_hr, __FILE__, __LINE__);                                                                                                        \
            KASSERT(false);                                                                                                                                                                            \
        }                                                                                                                                                                                              \
    } while (0)

struct D3d11Device
{
    ID3D11Device*         device;
    ID3D11DeviceContext*  context;
    // Null if the driver can't clear rects, which partial repaints need
    ID3D11DeviceContext1* context_clear_view;
    // WARP
    bool                  software;
    char                  gpu_name[160];

#if defined(KRAFT_DEBUG)
    // Null without the debug layer
    ID3D11InfoQueue* info_queue;
#endif
};

static D3d11Device g_d3d11_device;

template <typename T> static void D3d11Release(T** object) {
    if (*object) {
        (*object)->Release();
        *object = nullptr;
    }
}

static void D3d11SetObjectName(ID3D11DeviceChild* object, const char* name) {
#if defined(KRAFT_DEBUG)
    // WKPDID_D3DDebugObjectName; using the real one means linking dxguid.lib
    static const GUID debug_object_name = {0x429b8c22, 0x9188, 0x4b0c, {0x87, 0x42, 0xac, 0xb0, 0xbf, 0x85, 0xc2, 0x00}};
    if (object && name) {
        object->SetPrivateData(debug_object_name, (UINT)CStringLength((u8*)name), name);
    }
#else
    (void)object;
    (void)name;
#endif
}

static void D3d11DestroyDevice() {
    D3d11Release(&g_d3d11_device.context_clear_view);
#if defined(KRAFT_DEBUG)
    D3d11Release(&g_d3d11_device.info_queue);
#endif
    D3d11Release(&g_d3d11_device.context);
    D3d11Release(&g_d3d11_device.device);
    g_d3d11_device = {};
}

// Creates the device on the preferred GPU, or falls back to WARP when no GPU works
// The swapchain has to be made with *out_factory, which the caller releases
static bool D3d11CreateDevice(const GraphicsDeviceDescription* description, IDXGIFactory2** out_factory) {
    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL level = {};
    UINT              flags = 0;
#if defined(KRAFT_DEBUG)
    flags |= description->enable_validation ? D3D11_CREATE_DEVICE_DEBUG : 0;
#endif

    // Find the GPU that fits gpu_preference best; there's none without a working graphics driver
    IDXGIFactory1* factory = nullptr;
    IDXGIAdapter1* adapter = nullptr;
    if (description->gpu_preference != GPU_PREFERENCE_SOFTWARE && SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory))) {
        u8             display_luid[KRAFT_GPU_LUID_SIZE];
        IDXGIFactory4* by_luid = nullptr;
        if (description->gpu_preference == GPU_PREFERENCE_DISPLAY && FindDisplayGpuLuid(description->window, display_luid) &&
            SUCCEEDED(factory->QueryInterface(__uuidof(IDXGIFactory4), (void**)&by_luid))) {
            LUID luid = {};
            MemCpy(&luid, display_luid, sizeof(luid));
            by_luid->EnumAdapterByLuid(luid, __uuidof(IDXGIAdapter1), (void**)&adapter);
            by_luid->Release();
        }

        // Prefer the integrated GPU: a discrete card's driver uses 80 MB or more of the app's memory
        IDXGIFactory6* by_preference = nullptr;
        if (!adapter && SUCCEEDED(factory->QueryInterface(__uuidof(IDXGIFactory6), (void**)&by_preference))) {
            DXGI_GPU_PREFERENCE preference = description->gpu_preference == GPU_PREFERENCE_DISCRETE ? DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE : DXGI_GPU_PREFERENCE_MINIMUM_POWER;
            by_preference->EnumAdapterByGpuPreference(0, preference, __uuidof(IDXGIAdapter1), (void**)&adapter);
            by_preference->Release();
        }

        if (!adapter) {
            factory->EnumAdapters1(0, &adapter);
        }

        factory->Release();
    }

    HRESULT created = E_FAIL;
    for (u32 attempt = 0; attempt < 2 && adapter && FAILED(created); attempt++) {
        created = D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, levels, KRAFT_C_ARRAY_SIZE(levels), D3D11_SDK_VERSION, &g_d3d11_device.device, &level, &g_d3d11_device.context);
        if (FAILED(created) && (flags & D3D11_CREATE_DEVICE_DEBUG)) {
            KWARN("[d3d11] the debug layer is not installed (Optional features > Graphics Tools), so validation is off");
            flags &= ~D3D11_CREATE_DEVICE_DEBUG;
        } else {
            break;
        }
    }

    D3d11Release(&adapter);
    if (FAILED(created)) {
        if (description->gpu_preference != GPU_PREFERENCE_SOFTWARE) {
            KWARN("[d3d11] no graphics adapter could make a device (0x%08X), drawing in software", (unsigned)created);
        }

        created = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, KRAFT_C_ARRAY_SIZE(levels), D3D11_SDK_VERSION, &g_d3d11_device.device, &level, &g_d3d11_device.context);
    }

    if (FAILED(created)) {
        KERROR("[d3d11] D3D11CreateDevice failed: 0x%08X", (unsigned)created);
        D3d11DestroyDevice();
        return false;
    }

#if defined(KRAFT_DEBUG)
    if ((flags & D3D11_CREATE_DEVICE_DEBUG) && SUCCEEDED(g_d3d11_device.device->QueryInterface(__uuidof(ID3D11InfoQueue), (void**)&g_d3d11_device.info_queue))) {
        KINFO("[d3d11] debug layer on; its warnings and errors are logged");
    }
#endif

    // Get the factory from the device, since a software device has its own adapter
    IDXGIDevice*   dxgi_device = nullptr;
    IDXGIAdapter*  device_adapter = nullptr;
    IDXGIAdapter1* described_adapter = nullptr;
    KRAFT_D3D11_CHECK(g_d3d11_device.device->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgi_device));
    KRAFT_D3D11_CHECK(dxgi_device->GetAdapter(&device_adapter));
    KRAFT_D3D11_CHECK(device_adapter->GetParent(__uuidof(IDXGIFactory2), (void**)out_factory));
    KRAFT_D3D11_CHECK(device_adapter->QueryInterface(__uuidof(IDXGIAdapter1), (void**)&described_adapter));
    DXGI_ADAPTER_DESC1 adapter_desc = {};
    described_adapter->GetDesc1(&adapter_desc);
    D3d11Release(&described_adapter);
    D3d11Release(&device_adapter);
    D3d11Release(&dxgi_device);

    // In a VM without a GPU, the Basic Render Driver doesn't set the software flag, so check its vendor and device ids too
    g_d3d11_device.software = (adapter_desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0 || (adapter_desc.VendorId == 0x1414 && adapter_desc.DeviceId == 0x8C);

    // Unified memory means it's an integrated GPU
    const char*                       kind = g_d3d11_device.software ? "software" : "hardware";
    D3D11_FEATURE_DATA_D3D11_OPTIONS2 options = {};
    if (!g_d3d11_device.software && SUCCEEDED(g_d3d11_device.device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS2, &options, sizeof(options)))) {
        kind = options.UnifiedMemoryArchitecture ? "integrated" : "discrete";
    }

    TempArena scratch = ScratchBegin(nullptr, 0);
    String8   adapter_name = String8FromWide(scratch.arena, adapter_desc.Description);
    kraft_snprintf(g_d3d11_device.gpu_name, sizeof(g_d3d11_device.gpu_name), "%.*s (%s)", (int)adapter_name.count, (const char*)adapter_name.ptr, kind);
    ScratchEnd(scratch);
    KINFO("[d3d11] gpu: %s, feature level %u_%u", g_d3d11_device.gpu_name, ((u32)level >> 12) & 0xF, ((u32)level >> 8) & 0xF);

    D3D11_FEATURE_DATA_D3D11_OPTIONS clear_options = {};
    if (SUCCEEDED(g_d3d11_device.device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &clear_options, sizeof(clear_options))) && clear_options.ClearView) {
        g_d3d11_device.context->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&g_d3d11_device.context_clear_view);
    }

    return true;
}

} // namespace kraft::r
