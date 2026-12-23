// Shared by the 2D and 3D renderers
#pragma once

#include <volk/volk.h>

#if defined(KRAFT_PLATFORM_WINDOWS)
// For listing the display adapters
#include <cfgmgr32.h>
#pragma comment(lib, "cfgmgr32.lib")
#endif

namespace kraft {

// Checks if Vulkan supports an instance extension
// maybe_unused because the 3D renderer only calls it in debug builds
[[maybe_unused]] static bool VulkanInstanceHasExtension(const char* name) {
    u32 count = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);

    TempArena              scratch = ScratchBegin(nullptr, 0);
    VkExtensionProperties* properties = ArenaPushArray(scratch.arena, VkExtensionProperties, count);
    vkEnumerateInstanceExtensionProperties(nullptr, &count, properties);

    bool found = false;
    for (u32 i = 0; i < count && !found; i++) {
        found = strcmp(properties[i].extensionName, name) == 0;
    }

    ScratchEnd(scratch);
    return found;
}

// Checks if a Vulkan layer is installed
// maybe_unused because renderers only call it in debug builds
[[maybe_unused]] static bool VulkanInstanceHasLayer(const char* name) {
    u32 count = 0;
    vkEnumerateInstanceLayerProperties(&count, nullptr);

    TempArena          scratch = ScratchBegin(nullptr, 0);
    VkLayerProperties* properties = ArenaPushArray(scratch.arena, VkLayerProperties, count);
    vkEnumerateInstanceLayerProperties(&count, properties);

    bool found = false;
    for (u32 i = 0; i < count && !found; i++) {
        found = strcmp(properties[i].layerName, name) == 0;
    }

    ScratchEnd(scratch);
    return found;
}

static bool VulkanDeviceHasExtension(VkPhysicalDevice device, const char* name) {
    u32 count = 0;
    vkEnumerateDeviceExtensionProperties(device, nullptr, &count, nullptr);

    TempArena              scratch = ScratchBegin(nullptr, 0);
    VkExtensionProperties* properties = ArenaPushArray(scratch.arena, VkExtensionProperties, count);
    vkEnumerateDeviceExtensionProperties(device, nullptr, &count, properties);

    bool found = false;
    for (u32 i = 0; i < count && !found; i++) {
        found = strcmp(properties[i].extensionName, name) == 0;
    }

    ScratchEnd(scratch);
    return found;
}

static const char* VulkanDeviceTypeName(VkPhysicalDeviceType type) {
    switch (type) {
        case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:   return "discrete";
        case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return "integrated";
        case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:    return "virtual";
        case VK_PHYSICAL_DEVICE_TYPE_CPU:            return "CPU";
        default:                                     return "other";
    }
}

// Scores how well a GPU fits `preference`; the one with the highest score is used
// display_luid: the GPU the monitor is connected to, or null if unknown
// Needs Vulkan 1.1 for vkGetPhysicalDeviceProperties2
static i32 VulkanScoreDevice(VkPhysicalDevice device, GpuPreference preference, const u8* display_luid) {
    VkPhysicalDeviceIDProperties id_properties = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
    VkPhysicalDeviceProperties2  properties = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    properties.pNext = &id_properties;
    vkGetPhysicalDeviceProperties2(device, &properties);

    VkPhysicalDeviceType type = properties.properties.deviceType;
    switch (preference) {
        case GPU_PREFERENCE_DISCRETE: {
            if (type == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
                return 1000;
            }
        } break;
        case GPU_PREFERENCE_INTEGRATED: {
            if (type == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
                return 1000;
            }
        } break;
        case GPU_PREFERENCE_DISPLAY: {
            if (display_luid && id_properties.deviceLUIDValid && MemCmp(id_properties.deviceLUID, display_luid, VK_LUID_SIZE) == 0) {
                return 1000;
            }
        } break;
        case GPU_PREFERENCE_SOFTWARE: {
            if (type == VK_PHYSICAL_DEVICE_TYPE_CPU) {
                return 1000;
            }
        } break;
    }

    bool discrete_first = preference == GPU_PREFERENCE_DISCRETE;
    switch (type) {
        case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:   return discrete_first ? 400 : 300;
        case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return discrete_first ? 300 : 400;
        case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:    return 200;
        case VK_PHYSICAL_DEVICE_TYPE_CPU:            return 100;
        default:                                     return 50;
    }
}

#if defined(KRAFT_PLATFORM_WINDOWS)
static_assert(VK_LUID_SIZE == KRAFT_GPU_LUID_SIZE);

#define KRAFT_VULKAN_MAX_DRIVERS 16

// Makes Vulkan load only the driver in `manifest`, or every driver if it's empty
// The loader reads VK_DRIVER_FILES on every vkCreateInstance
static void VulkanSetDriverFilter(String8 manifest) {
    if (manifest.count == 0) {
        SetEnvironmentVariableA("VK_DRIVER_FILES", nullptr);
        return;
    }

    TempArena scratch = ScratchBegin(nullptr, 0);
    SetEnvironmentVariableA("VK_DRIVER_FILES", (const char*)StringCopy(scratch.arena, manifest).ptr);
    ScratchEnd(scratch);
}

// Returns the name a GPU preference has in the driver hint file
static const char* VulkanDriverHintPreferenceName(GpuPreference preference) {
    switch (preference) {
        case GPU_PREFERENCE_DISCRETE:   return "discrete";
        case GPU_PREFERENCE_INTEGRATED: return "integrated";
        case GPU_PREFERENCE_DISPLAY:    return "display";
        case GPU_PREFERENCE_SOFTWARE:   return "software";
    }

    return "unknown";
}

// Finds the driver with the best GPU, by trying each one with a temporary instance
// There's no surface yet, so the caller still has to check that the GPU can present
// Returns an empty string if there's nothing to choose between
static String8 VulkanDiscoverDriver(ArenaAllocator* arena, GpuPreference preference, const u8* display_luid) {
    TempArena scratch = ScratchBegin(&arena, 1);
    String8   manifests[KRAFT_VULKAN_MAX_DRIVERS];
    u32       manifest_count = 0;

    // Drivers listed under Khronos' registry key
    for (HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
        HKEY key = nullptr;
        if (RegOpenKeyExA(root, "SOFTWARE\\Khronos\\Vulkan\\Drivers", 0, KEY_READ, &key) != ERROR_SUCCESS) {
            continue;
        }

        for (DWORD index = 0; manifest_count < KRAFT_VULKAN_MAX_DRIVERS; index++) {
            char  name[1024];
            DWORD name_length = sizeof(name);
            DWORD type = 0;
            u8    data[8];
            DWORD data_size = sizeof(data);
            if (RegEnumValueA(key, index, name, &name_length, nullptr, &type, data, &data_size) != ERROR_SUCCESS) {
                break;
            }

            // 0 means the driver is enabled
            if (data_size == 4 && *(u32*)data != 0) {
                continue;
            }

            manifests[manifest_count++] = StringCopy(scratch.arena, String8FromPtrAndLength((u8*)name, name_length));
        }

        RegCloseKey(key);
    }

    // Drivers from the driver store are registered on the display adapters, sometimes with several paths
    // Only look at adapters that are present: the registry also keeps old drivers, and loading a leftover NVIDIA driver next to the new one crashed vkCreateInstance about 1 time in 5
    const char* display_class = "{4d36e968-e325-11ce-bfc1-08002be10318}";
    ULONG       flags = CM_GETIDLIST_FILTER_CLASS | CM_GETIDLIST_FILTER_PRESENT;
    ULONG       ids_size = 0;
    if (CM_Get_Device_ID_List_SizeA(&ids_size, display_class, flags) != CR_SUCCESS) {
        ids_size = 0;
    }

    // A list of null-terminated strings, ending with an empty one
    char* ids = ArenaPushArray(scratch.arena, char, ids_size + 1);
    if (CM_Get_Device_ID_ListA(display_class, ids, ids_size, flags) != CR_SUCCESS) {
        ids[0] = 0;
    }

    for (char* id = ids; *id && manifest_count < KRAFT_VULKAN_MAX_DRIVERS; id += String8FromCString(id).count + 1) {
        DEVINST adapter = 0;
        HKEY    adapter_key = nullptr;
        if (CM_Locate_DevNodeA(&adapter, id, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS ||
            CM_Open_DevNode_Key(adapter, KEY_QUERY_VALUE, 0, RegDisposition_OpenExisting, &adapter_key, CM_REGISTRY_SOFTWARE) != CR_SUCCESS) {
            continue;
        }

        char  paths[2048] = {};
        DWORD paths_size = sizeof(paths) - 1;
        DWORD type = 0;
        if (RegQueryValueExA(adapter_key, "VulkanDriverName", nullptr, &type, (u8*)paths, &paths_size) == ERROR_SUCCESS) {
            u64 offset = 0;
            while (offset < paths_size && paths[offset] != 0 && manifest_count < KRAFT_VULKAN_MAX_DRIVERS) {
                String8 path = String8FromCString(paths + offset);
                bool    listed = false;
                for (u32 i = 0; i < manifest_count && !listed; i++) {
                    listed = StringEqual(manifests[i], path);
                }

                if (!listed) {
                    manifests[manifest_count++] = StringCopy(scratch.arena, path);
                }

                offset += path.count + 1;
            }
        }

        RegCloseKey(adapter_key);
    }

    // Try each one
    String8 best = {};
    i32     best_score = -1;
    for (u32 i = 0; manifest_count > 1 && i < manifest_count; i++) {
        VulkanSetDriverFilter(manifests[i]);

        VkApplicationInfo app_info = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app_info.apiVersion = VK_API_VERSION_1_1;
        VkInstanceCreateInfo instance_create_info = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        instance_create_info.pApplicationInfo = &app_info;

        VkInstance probe = VK_NULL_HANDLE;
        if (vkCreateInstance(&instance_create_info, nullptr, &probe) != VK_SUCCESS) {
            continue;
        }

        volkLoadInstanceOnly(probe);

        u32 device_count = 0;
        vkEnumeratePhysicalDevices(probe, &device_count, nullptr);
        TempArena         devices_scratch = TempBegin(scratch.arena);
        VkPhysicalDevice* devices = ArenaPushArray(scratch.arena, VkPhysicalDevice, device_count);
        vkEnumeratePhysicalDevices(probe, &device_count, devices);
        for (u32 j = 0; j < device_count; j++) {
            i32 score = VulkanScoreDevice(devices[j], preference, display_luid);
            if (score > best_score) {
                best_score = score;
                best = manifests[i];
            }
        }

        TempEnd(devices_scratch);
        vkDestroyInstance(probe, nullptr);
    }

    VulkanSetDriverFilter({});
    best = StringCopy(arena, best);
    ScratchEnd(scratch);

    if (best.count > 0) {
        KINFO("[vulkan] Of %u drivers, %S serves the preferred GPU", manifest_count, best);
    }

    return best;
}
#endif

} // namespace kraft
