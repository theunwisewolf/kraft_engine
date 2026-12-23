#pragma once

// volk loads Vulkan at runtime, so an app can start on a machine without it
#define VOLK_IMPLEMENTATION
#include <volk/volk.h>

#include <renderer/gpu/kraft_gpu.h>
#include <renderer/kraft_renderer_types.h>
#include <renderer/kraft_resource_pool.inl>
#include <renderer/kraft_resource_manager.h>
#include <renderer/vulkan/kraft_vulkan_backend.h>

#define KRAFT_VK_CHECK(expression)                                                                                                                                                                     \
    do {                                                                                                                                                                                               \
        KRAFT_ASSERT(expression == VK_SUCCESS)                                                                                                                                                         \
    } while (0)

#ifdef KRAFT_RENDERER_DEBUG
// Does nothing without VK_EXT_debug_utils
#define KRAFT_RENDERER_SET_OBJECT_NAME(object, type, name) kraft::r::VulkanSetObjectName((u64)(object), type, name)
#else
#define KRAFT_RENDERER_SET_OBJECT_NAME(object, type, name)
#endif

namespace kraft::r {

struct VulkanQueueFamilyInfo
{
    i32 graphics_queue_index;
    i32 compute_queue_index;
    i32 transfer_queue_index;
    i32 present_queue_index;
};

struct VulkanPhysicalDevice
{
    VkPhysicalDevice                 handle;
    VkPhysicalDeviceProperties       properties;
    VkPhysicalDeviceFeatures         features;
    VkPhysicalDeviceMemoryProperties memory_properties;
    VulkanQueueFamilyInfo            queue_family_info;
    // VK_FORMAT_UNDEFINED if VulkanDeviceDescription::depth_buffer is off
    VkFormat                         depth_buffer_format;
    bool                             supports_device_local_host_visible;
};

struct VulkanLogicalDevice
{
    VkDevice handle;
    VkQueue  graphics_queue;
    VkQueue  compute_queue;
    VkQueue  transfer_queue;
    VkQueue  present_queue;
};

struct VulkanOptionalExtension
{
    const char* name;
    // An optional instance extension this one needs, or null; for instance extensions, it has to be earlier in the list
    const char* instance_extension;
    // Device extensions only: the extension's feature struct, or null
    // VulkanCreateDevice fills it in with the features the GPU has and enables them
    void*       features;
    // Set by VulkanCreateDevice
    bool        enabled;
};

struct VulkanDeviceDescription
{
    // The GPU has to be able to present to this window
    Window*                    window;
    u32                        api_version;
    GpuPreference              gpu_preference;
    // Windows only: the chosen GPU's driver is saved in this file, so the next launch loads only that driver
    // Leave empty to load every driver
    String8                    gpu_driver_hint_path;
    // Extra queues to ask for, on top of graphics and present
    bool                       compute;
    bool                       transfer;
    // Needs a GPU with a depth format; the chosen one is in VulkanPhysicalDevice::depth_buffer_format
    bool                       depth_buffer;
    // Required; VK_KHR_portability_subset is added automatically where Vulkan needs it
    const char**               device_extensions;
    u32                        device_extension_count;
    // Required; creating the device fails without them
    VkPhysicalDeviceFeatures2* features;
    VkPhysicalDeviceFeatures   optional_features;
    VulkanOptionalExtension*   optional_instance_extensions;
    u32                        optional_instance_extension_count;
    VulkanOptionalExtension*   optional_device_extensions;
    u32                        optional_device_extension_count;
    // Debug builds only
    bool                       enable_validation;
    // Initial size of the texture pool
    u32                        texture_capacity;
};

struct VulkanDevice
{
    VkInstance             instance;
    VkAllocationCallbacks* allocation_callbacks;
    VkSurfaceKHR           surface;
    VulkanPhysicalDevice   physical_device;
    VulkanLogicalDevice    logical_device;
    char                   gpu_name[160];
    // For the main thread
    Handle<CommandPool>    graphics_command_pool;
    // Goes up when a second renderer joins, such as render2d for an overlay; the device is destroyed when the last one leaves
    u32                    user_count;

#ifdef KRAFT_RENDERER_DEBUG
    VkDebugUtilsMessengerEXT debug_messenger;
    // VK_EXT_debug_utils is enabled
    bool                     debug_utils;
#endif
};

static VulkanDevice g_vulkan_device = {};

#ifdef KRAFT_RENDERER_DEBUG
static VkBool32
VulkanDebugMessenger(VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT types, const VkDebugUtilsMessengerCallbackDataEXT* callback_data, void* user_data) {
    switch (severity) {
        case VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT: {
            KERROR("[vk] %s", callback_data->pMessage);
        } break;

        case VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT: {
            KWARN("%s", callback_data->pMessage);
        } break;

        case VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT: {
            KDEBUG("%s", callback_data->pMessage);
        } break;

        case VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT: {
            KDEBUG("%s", callback_data->pMessage);
        } break;

        case VK_DEBUG_UTILS_MESSAGE_SEVERITY_FLAG_BITS_MAX_ENUM_EXT: break;
    }

    return VK_FALSE;
}

static void VulkanSetObjectName(u64 object, VkObjectType object_type, const char* name) {
    if (!g_vulkan_device.debug_utils) {
        return;
    }

    VkDebugUtilsObjectNameInfoEXT name_info = {VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT};
    name_info.objectType = object_type;
    name_info.objectHandle = object;
    name_info.pObjectName = name;
    vkSetDebugUtilsObjectNameEXT(g_vulkan_device.logical_device.handle, &name_info);
}
#endif

// Destroys the surface and the instance, and clears g_vulkan_device; the logical device has to be destroyed first
static void VulkanDestroyInstance() {
#ifdef KRAFT_RENDERER_DEBUG
    if (g_vulkan_device.debug_messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT destroy_messenger = (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(g_vulkan_device.instance, "vkDestroyDebugUtilsMessengerEXT");
        if (destroy_messenger) {
            destroy_messenger(g_vulkan_device.instance, g_vulkan_device.debug_messenger, g_vulkan_device.allocation_callbacks);
        }
    }
#endif

    if (g_vulkan_device.surface) {
        vkDestroySurfaceKHR(g_vulkan_device.instance, g_vulkan_device.surface, g_vulkan_device.allocation_callbacks);
    }

    if (g_vulkan_device.instance) {
        vkDestroyInstance(g_vulkan_device.instance, g_vulkan_device.allocation_callbacks);
    }

    g_vulkan_device = {};
}

// Creates the instance, and the window's surface
// Call VulkanDestroyInstance even if this returns false
static bool VulkanCreateInstance(const VulkanDeviceDescription* description) {
    VkApplicationInfo app_info = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app_info.apiVersion = description->api_version;
    app_info.pApplicationName = "kraft_vk_app";
    app_info.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    app_info.pEngineName = "kraft_vk_engine";
    app_info.engineVersion = VK_MAKE_VERSION(0, 1, 0);

    VkInstanceCreateInfo instance_create_info = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    instance_create_info.pApplicationInfo = &app_info;
    instance_create_info.flags = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;

    // Instance level extensions
    const char* instance_extensions[16];
    u32         instance_extension_count = 0;
    instance_extensions[instance_extension_count++] = VK_KHR_SURFACE_EXTENSION_NAME;
    instance_extensions[instance_extension_count++] = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
    instance_extensions[instance_extension_count++] = VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME;
#if defined(KRAFT_PLATFORM_WINDOWS)
    instance_extensions[instance_extension_count++] = "VK_KHR_win32_surface";
#elif defined(KRAFT_PLATFORM_MACOS)
    instance_extensions[instance_extension_count++] = "VK_EXT_metal_surface";
#elif defined(KRAFT_PLATFORM_LINUX)
    instance_extensions[instance_extension_count++] = "VK_KHR_xcb_surface";
#endif

    // Leave room for debug utils
    for (u32 i = 0; i < description->optional_instance_extension_count; i++) {
        VulkanOptionalExtension* extension = &description->optional_instance_extensions[i];
        bool                     has_dependency = !extension->instance_extension;
        for (u32 j = 0; j < i && !has_dependency; j++) {
            const VulkanOptionalExtension* earlier = &description->optional_instance_extensions[j];
            has_dependency = earlier->enabled && strcmp(earlier->name, extension->instance_extension) == 0;
        }

        extension->enabled = has_dependency && instance_extension_count < KRAFT_C_ARRAY_SIZE(instance_extensions) - 1 && VulkanInstanceHasExtension(extension->name);
        if (extension->enabled) {
            instance_extensions[instance_extension_count++] = extension->name;
        }
    }

    const char* instance_layers[1];
    u32         instance_layer_count = 0;

#ifdef KRAFT_RENDERER_DEBUG
    // The validation layer comes with the Vulkan SDK, so it may not be installed
    if (description->enable_validation) {
        if (VulkanInstanceHasLayer("VK_LAYER_KHRONOS_validation")) {
            instance_layers[instance_layer_count++] = "VK_LAYER_KHRONOS_validation";
        } else {
            KWARN("[VulkanCreateDevice]: VK_LAYER_KHRONOS_validation isn't installed, so Vulkan calls won't be validated");
        }
    }

    // For validation messages and object names
    bool has_debug_utils = VulkanInstanceHasExtension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    if (has_debug_utils) {
        instance_extensions[instance_extension_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    }
#endif

    KINFO("[VulkanCreateDevice]: Instance extensions:");
    for (u32 i = 0; i < instance_extension_count; ++i) {
        KINFO("[VulkanCreateDevice]: %s", instance_extensions[i]);
    }

    instance_create_info.enabledExtensionCount = instance_extension_count;
    instance_create_info.ppEnabledExtensionNames = instance_extensions;
    instance_create_info.enabledLayerCount = instance_layer_count;
    instance_create_info.ppEnabledLayerNames = instance_layers;

    VkResult result = vkCreateInstance(&instance_create_info, g_vulkan_device.allocation_callbacks, &g_vulkan_device.instance);
    if (result != VK_SUCCESS) {
        KERROR("[VulkanCreateDevice]: vkCreateInstance failed with %d", result);
        g_vulkan_device.instance = 0;
        return false;
    }

    volkLoadInstance(g_vulkan_device.instance);

#ifdef KRAFT_RENDERER_DEBUG
    if (has_debug_utils) {
        u32 log_level = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT;

        VkDebugUtilsMessengerCreateInfoEXT debug_utils_messenger_create_info = {VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        debug_utils_messenger_create_info.messageSeverity = log_level;
        debug_utils_messenger_create_info.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        debug_utils_messenger_create_info.pfnUserCallback = VulkanDebugMessenger;
        debug_utils_messenger_create_info.pUserData = 0;

        PFN_vkCreateDebugUtilsMessengerEXT create_messenger = (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(g_vulkan_device.instance, "vkCreateDebugUtilsMessengerEXT");
        result = create_messenger ? create_messenger(g_vulkan_device.instance, &debug_utils_messenger_create_info, g_vulkan_device.allocation_callbacks, &g_vulkan_device.debug_messenger)
                                  : VK_ERROR_EXTENSION_NOT_PRESENT;
        if (result != VK_SUCCESS) {
            KWARN("[VulkanCreateDevice]: Couldn't create the debug messenger (%d), so validation messages won't be logged", result);
            g_vulkan_device.debug_messenger = 0;
        }

        g_vulkan_device.debug_utils = true;
    }
#endif

    result = (VkResult)description->window->CreateVulkanSurface(g_vulkan_device.instance, (VkSurfaceKHR_T**)&g_vulkan_device.surface);
    if (result != VK_SUCCESS) {
        KERROR("[VulkanCreateDevice]: Couldn't create a surface for the window (%d)", result);
        g_vulkan_device.surface = 0;
        return false;
    }

    return true;
}

//
// Choosing the GPU
//

// Picks the GPU to use, from those that have everything `description` needs
// display_luid: the GPU the monitor is connected to, or null if unknown
// Returns false if there's no such GPU
static bool VulkanSelectPhysicalDevice(const VulkanDeviceDescription* description, const u8* display_luid) {
    g_vulkan_device.physical_device = {};

    u32 device_count = 0;
    KRAFT_VK_CHECK(vkEnumeratePhysicalDevices(g_vulkan_device.instance, &device_count, nullptr));
    if (device_count <= 0) {
        KERROR("[VulkanSelectPhysicalDevice]: No vulkan capable physical devices found!");
        return false;
    }

    TempArena         scratch = ScratchBegin(nullptr, 0);
    VkPhysicalDevice* physical_devices = ArenaPushArray(scratch.arena, VkPhysicalDevice, device_count);
    KRAFT_VK_CHECK(vkEnumeratePhysicalDevices(g_vulkan_device.instance, &device_count, physical_devices));

    VulkanPhysicalDevice* suitable_physical_devices = ArenaPushArray(scratch.arena, VulkanPhysicalDevice, device_count);

    int suitable_physical_devices_count = 0;
    for (u32 i = 0; i < device_count; ++i) {
        VkPhysicalDevice           physical_device = physical_devices[i];
        VkSurfaceKHR               surface = g_vulkan_device.surface;
        VkPhysicalDeviceProperties properties = {};
        vkGetPhysicalDeviceProperties(physical_device, &properties);

        KDEBUG("[VulkanSelectPhysicalDevice]: Checking device %s", properties.deviceName);
        if (properties.apiVersion < description->api_version) {
            KDEBUG(
                "[VulkanSelectPhysicalDevice]: Skipping device %s because it has Vulkan %d.%d, older than %d.%d",
                properties.deviceName,
                VK_VERSION_MAJOR(properties.apiVersion),
                VK_VERSION_MINOR(properties.apiVersion),
                VK_VERSION_MAJOR(description->api_version),
                VK_VERSION_MINOR(description->api_version)
            );

            continue;
        }

        VkPhysicalDeviceFeatures features = {};
        vkGetPhysicalDeviceFeatures(physical_device, &features);

        VkPhysicalDeviceMemoryProperties memory_properties = {};
        vkGetPhysicalDeviceMemoryProperties(physical_device, &memory_properties);

        bool supports_device_local_host_visible = false;
        for (u32 j = 0; j < memory_properties.memoryTypeCount; ++j) {
            if (((memory_properties.memoryTypes[j].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0) &&
                ((memory_properties.memoryTypes[j].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0)) {
                supports_device_local_host_visible = true;
                break;
            }
        }

        // Queues: prefer families that only do transfers or only do compute
        VulkanQueueFamilyInfo queue_family_info = {-1, -1, -1, -1};
        u32                   queue_family_count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physical_device, &queue_family_count, nullptr);
        VkQueueFamilyProperties* queue_families = ArenaPushArray(scratch.arena, VkQueueFamilyProperties, queue_family_count);
        vkGetPhysicalDeviceQueueFamilyProperties(physical_device, &queue_family_count, queue_families);

        int min_transfer_score = 0xffff;
        int min_compute_score = 0xffff;
        for (u32 j = 0; j < queue_family_count; ++j) {
            VkQueueFlags queue_flags = queue_families[j].queueFlags;
            int          transfer_score = 0;
            int          compute_score = 0;

            if (queue_flags & VK_QUEUE_GRAPHICS_BIT) {
                transfer_score++;
                compute_score++;
                queue_family_info.graphics_queue_index = j;
            }

            if (queue_flags & VK_QUEUE_COMPUTE_BIT) {
                transfer_score++;

                // This queue also supports transfer
                if (queue_flags & VK_QUEUE_TRANSFER_BIT) {
                    compute_score++;
                }

                if (compute_score < min_compute_score) {
                    queue_family_info.compute_queue_index = j;
                    min_compute_score = compute_score;
                }
            }

            if ((queue_flags & VK_QUEUE_TRANSFER_BIT) && transfer_score < min_transfer_score) {
                queue_family_info.transfer_queue_index = j;
                min_transfer_score = transfer_score;
            }

            VkBool32 presents = VK_FALSE;
            KRAFT_VK_CHECK(vkGetPhysicalDeviceSurfaceSupportKHR(physical_device, j, surface, &presents));
            if (presents) {
                queue_family_info.present_queue_index = j;
            }
        }

        // Use one queue for drawing and presenting if possible
        if (queue_family_info.graphics_queue_index != -1) {
            VkBool32 graphics_presents = VK_FALSE;
            KRAFT_VK_CHECK(vkGetPhysicalDeviceSurfaceSupportKHR(physical_device, (u32)queue_family_info.graphics_queue_index, surface, &graphics_presents));
            if (graphics_presents) {
                queue_family_info.present_queue_index = queue_family_info.graphics_queue_index;
            }
        }

        const char* missing_queue = nullptr;
        missing_queue = queue_family_info.present_queue_index == -1 ? "present" : missing_queue;
        missing_queue = description->transfer && queue_family_info.transfer_queue_index == -1 ? "transfer" : missing_queue;
        missing_queue = description->compute && queue_family_info.compute_queue_index == -1 ? "compute" : missing_queue;
        missing_queue = queue_family_info.graphics_queue_index == -1 ? "graphics" : missing_queue;
        if (missing_queue) {
            KDEBUG("[VulkanSelectPhysicalDevice]: Skipping device %s because it has no %s queue", properties.deviceName, missing_queue);
            continue;
        }

        // Extensions
        const char* missing_extension = nullptr;
        for (u32 j = 0; j < description->device_extension_count && !missing_extension; ++j) {
            missing_extension = VulkanDeviceHasExtension(physical_device, description->device_extensions[j]) ? nullptr : description->device_extensions[j];
        }

        if (missing_extension) {
            KINFO("[VulkanSelectPhysicalDevice]: Skipping device %s because it doesn't support %s", properties.deviceName, missing_extension);
            continue;
        }

        // Depth format
        VkFormat depth_buffer_format = VK_FORMAT_UNDEFINED;
        if (description->depth_buffer) {
            VkFormat candidates[] = {
                VK_FORMAT_D32_SFLOAT,
                VK_FORMAT_D32_SFLOAT_S8_UINT,
                VK_FORMAT_D24_UNORM_S8_UINT,
                VK_FORMAT_D16_UNORM_S8_UINT,
                VK_FORMAT_D16_UNORM,
            };

            for (u32 j = 0; j < KRAFT_C_ARRAY_SIZE(candidates) && depth_buffer_format == VK_FORMAT_UNDEFINED; ++j) {
                VkFormatProperties format_properties;
                vkGetPhysicalDeviceFormatProperties(physical_device, candidates[j], &format_properties);
                if ((format_properties.linearTilingFeatures | format_properties.optimalTilingFeatures) & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
                    depth_buffer_format = candidates[j];
                }
            }

            if (depth_buffer_format == VK_FORMAT_UNDEFINED) {
                KDEBUG("[VulkanSelectPhysicalDevice]: Skipping device %s because it has no depth buffer format", properties.deviceName);
                continue;
            }
        }

        // The window's surface
        u32 format_count = 0;
        u32 present_mode_count = 0;
        KRAFT_VK_CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device, surface, &format_count, nullptr));
        KRAFT_VK_CHECK(vkGetPhysicalDeviceSurfacePresentModesKHR(physical_device, surface, &present_mode_count, nullptr));
        if (format_count == 0 || present_mode_count == 0) {
            KDEBUG("[VulkanSelectPhysicalDevice]: Skipping device %s because it has no formats or present modes for the window", properties.deviceName);
            continue;
        }

        VulkanPhysicalDevice out_physical_device = {};
        out_physical_device.handle = physical_device;
        out_physical_device.properties = properties;
        out_physical_device.features = features;
        out_physical_device.memory_properties = memory_properties;
        out_physical_device.queue_family_info = queue_family_info;
        out_physical_device.depth_buffer_format = depth_buffer_format;
        out_physical_device.supports_device_local_host_visible = supports_device_local_host_visible;

        suitable_physical_devices[suitable_physical_devices_count++] = out_physical_device;
    }

    if (suitable_physical_devices_count == 0) {
        KERROR("[VulkanSelectPhysicalDevice]: Failed to find a suitable physical device!");
        ScratchEnd(scratch);
        return false;
    }

    // Ties go to the first GPU
    i32 best_score = -1;
    for (int i = 0; i < suitable_physical_devices_count; i++) {
        i32 score = VulkanScoreDevice(suitable_physical_devices[i].handle, description->gpu_preference, display_luid);
        if (score > best_score) {
            best_score = score;
            g_vulkan_device.physical_device = suitable_physical_devices[i];
        }
    }

    VulkanPhysicalDevice* chosen = &g_vulkan_device.physical_device;
    kraft_snprintf(g_vulkan_device.gpu_name, sizeof(g_vulkan_device.gpu_name), "%s (%s)", chosen->properties.deviceName, VulkanDeviceTypeName(chosen->properties.deviceType));
    KINFO("Selected device: %s; %d of %d GPUs are suitable", g_vulkan_device.gpu_name, suitable_physical_devices_count, device_count);
    KINFO("Driver version: %d.%d.%d", VK_VERSION_MAJOR(chosen->properties.driverVersion), VK_VERSION_MINOR(chosen->properties.driverVersion), VK_VERSION_PATCH(chosen->properties.driverVersion));
    KINFO("Vulkan API version: %d.%d.%d", VK_VERSION_MAJOR(chosen->properties.apiVersion), VK_VERSION_MINOR(chosen->properties.apiVersion), VK_VERSION_PATCH(chosen->properties.apiVersion));

    for (u32 i = 0; i < chosen->memory_properties.memoryHeapCount; i++) {
        VkDeviceSize size = chosen->memory_properties.memoryHeaps[i].size;
        f32          size_in_gib = ((f32)size) / 1024.f / 1024.f / 1024.f;

        if (chosen->memory_properties.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
            KINFO("Local GPU memory: %.3f GiB", size_in_gib);
        } else {
            KINFO("Shared GPU memory: %.3f GiB", size_in_gib);
        }
    }

    ScratchEnd(scratch);
    return true;
}

//
// The device
//

// Creates the instance, surface, device and ResourceManager
// The first renderer on a window calls this; a second one, such as render2d drawing an overlay, adds itself to g_vulkan_device.user_count instead
// `arena` has to live until VulkanDestroyDevice
// Returns false if Vulkan isn't installed or no GPU is suitable; nothing needs cleaning up then
static bool VulkanCreateDevice(ArenaAllocator* arena, const VulkanDeviceDescription* description) {
    KASSERT(g_vulkan_device.instance == VK_NULL_HANDLE);

    // Fails if Vulkan isn't installed
    VkResult result = volkInitialize();
    if (result != VK_SUCCESS) {
        KERROR("[VulkanCreateDevice]: Vulkan isn't installed (volkInitialize returned %d)", result);
        return false;
    }

    g_vulkan_device = {};
    const u8* display_luid = nullptr;

#if defined(KRAFT_PLATFORM_WINDOWS)
    u8 display_luid_storage[VK_LUID_SIZE];
    if (description->gpu_preference == GPU_PREFERENCE_DISPLAY) {
        if (FindDisplayGpuLuid(description->window, display_luid_storage)) {
            display_luid = display_luid_storage;
        } else {
            KWARN("[VulkanCreateDevice]: Couldn't tell which GPU the window's monitor is on, so the integrated GPU is preferred");
        }
    }

    // Vulkan normally starts every installed driver, so a PC with two GPUs loads both vendors' drivers
    // To load only the preferred GPU's, the hint file has the path of its manifest on the first line, and the GPU preference on the second
    TempArena driver_scratch = ScratchBegin(&arena, 1);
    String8   driver_hint_path = description->gpu_driver_hint_path;
    String8   driver_manifest = {};
    String8   driver_preference = String8FromCString(VulkanDriverHintPreferenceName(description->gpu_preference));
    bool      driver_discovered = false;
    if (driver_hint_path.count > 0) {
        buffer hint = fs::FileExists(driver_hint_path) ? fs::ReadAllBytes(driver_scratch.arena, driver_hint_path) : buffer{};
        u64    manifest_end = 0;
        while (manifest_end < hint.count && hint.ptr[manifest_end] != '\n') {
            manifest_end++;
        }

        // Find the driver again if the hint is for another preference, or its driver was uninstalled
        String8 hint_preference = manifest_end < hint.count ? StringTrim(String8FromPtrAndLength(hint.ptr + manifest_end + 1, hint.count - manifest_end - 1)) : String8{};
        driver_manifest = StringCopy(driver_scratch.arena, String8FromPtrAndLength(hint.ptr, manifest_end));
        if (manifest_end == 0 || !StringEqual(hint_preference, driver_preference) || !fs::FileExists(driver_manifest)) {
            driver_manifest = VulkanDiscoverDriver(driver_scratch.arena, description->gpu_preference, display_luid);
            driver_discovered = driver_manifest.count > 0;
        }

        VulkanSetDriverFilter(driver_manifest);
    }
#else
    String8 driver_manifest = {};
#endif

    // If this fails with only one driver loaded, drop the hint and try again with all of them
    bool device_selected = false;
    for (u32 attempt = 0; attempt < 2 && !device_selected; attempt++) {
        device_selected = VulkanCreateInstance(description) && VulkanSelectPhysicalDevice(description, display_luid);
        if (!device_selected && attempt == 0 && driver_manifest.count > 0) {
            KWARN("[VulkanCreateDevice]: Starting with only the driver %S failed, so every driver is looked at", driver_manifest);
            VulkanDestroyInstance();
#if defined(KRAFT_PLATFORM_WINDOWS)
            VulkanSetDriverFilter({});
            fs::RemoveFile(driver_hint_path);
            driver_discovered = false;
#endif
            driver_manifest = {};
        } else if (!device_selected) {
            break;
        }
    }

#if defined(KRAFT_PLATFORM_WINDOWS)
    if (device_selected && driver_discovered) {
        String8        hint = StringFormat(driver_scratch.arena, "%S\n%S\n", driver_manifest, driver_preference);
        fs::FileHandle file = {};
        if (fs::OpenFile(driver_hint_path, fs::FILE_OPEN_MODE_WRITE, true, &file)) {
            fs::WriteFile(&file, hint.ptr, hint.count);
            fs::CloseFile(&file);
        } else {
            KWARN("[VulkanCreateDevice]: Couldn't write the GPU driver hint to %S", driver_hint_path);
        }
    }

    ScratchEnd(driver_scratch);
#endif

    if (!device_selected) {
        VulkanDestroyInstance();
        return false;
    }

    //
    // The logical device
    //

    // One queue per distinct family; compute and transfer only if asked for
    VulkanPhysicalDevice* physical_device = &g_vulkan_device.physical_device;
    VulkanQueueFamilyInfo family_info = physical_device->queue_family_info;
    family_info.compute_queue_index = description->compute ? family_info.compute_queue_index : -1;
    family_info.transfer_queue_index = description->transfer ? family_info.transfer_queue_index : -1;
    i32                     families[4] = {family_info.graphics_queue_index, family_info.compute_queue_index, family_info.transfer_queue_index, family_info.present_queue_index};
    VkDeviceQueueCreateInfo queue_create_infos[4] = {};
    u32                     queue_create_info_count = 0;
    f32                     queue_priorities = 1.0f;
    for (u32 i = 0; i < KRAFT_C_ARRAY_SIZE(families); ++i) {
        bool listed = families[i] < 0;
        for (u32 j = 0; j < queue_create_info_count && !listed; j++) {
            listed = queue_create_infos[j].queueFamilyIndex == (u32)families[i];
        }

        if (!listed) {
            VkDeviceQueueCreateInfo* queue_create_info = &queue_create_infos[queue_create_info_count++];
            queue_create_info->sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
            queue_create_info->queueFamilyIndex = (u32)families[i];
            queue_create_info->queueCount = 1;
            queue_create_info->pQueuePriorities = &queue_priorities;
        }
    }

    // Add the optional features the GPU has to the caller's chain
    VkPhysicalDeviceFeatures2 features = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    if (description->features) {
        features = *description->features;
    }

    const VkBool32* optional = (const VkBool32*)&description->optional_features;
    const VkBool32* supported = (const VkBool32*)&physical_device->features;
    VkBool32*       enabled = (VkBool32*)&features.features;
    for (u32 i = 0; i < sizeof(VkPhysicalDeviceFeatures) / sizeof(VkBool32); i++) {
        if (optional[i] && supported[i]) {
            enabled[i] = VK_TRUE;
        }
    }

    TempArena    scratch = ScratchBegin(nullptr, 0);
    const char** extensions = ArenaPushArray(scratch.arena, const char*, description->device_extension_count + description->optional_device_extension_count + 1);
    u32          extension_count = 0;
    for (u32 i = 0; i < description->device_extension_count; i++) {
        extensions[extension_count++] = description->device_extensions[i];
    }

    // Enable every feature of the optional extensions that the GPU has
    for (u32 i = 0; i < description->optional_device_extension_count; i++) {
        VulkanOptionalExtension* extension = &description->optional_device_extensions[i];
        bool                     instance_has_dependency = !extension->instance_extension;
        for (u32 j = 0; j < description->optional_instance_extension_count && !instance_has_dependency; j++) {
            const VulkanOptionalExtension* instance_extension = &description->optional_instance_extensions[j];
            instance_has_dependency = instance_extension->enabled && strcmp(instance_extension->name, extension->instance_extension) == 0;
        }

        extension->enabled = instance_has_dependency && VulkanDeviceHasExtension(physical_device->handle, extension->name);
        if (!extension->enabled) {
            continue;
        }

        extensions[extension_count++] = extension->name;
        if (extension->features) {
            VkBaseOutStructure* extension_features = (VkBaseOutStructure*)extension->features;
            extension_features->pNext = nullptr;

            VkPhysicalDeviceFeatures2 query = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
            query.pNext = extension_features;
            vkGetPhysicalDeviceFeatures2(physical_device->handle, &query);

            extension_features->pNext = (VkBaseOutStructure*)features.pNext;
            features.pNext = extension_features;
        }
    }

    // Vulkan requires VK_KHR_portability_subset to be enabled if the GPU has it
    if (VulkanDeviceHasExtension(physical_device->handle, "VK_KHR_portability_subset")) {
        extensions[extension_count++] = "VK_KHR_portability_subset";
    }

    VkDeviceCreateInfo device_create_info = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    device_create_info.queueCreateInfoCount = queue_create_info_count;
    device_create_info.pQueueCreateInfos = queue_create_infos;
    device_create_info.enabledExtensionCount = extension_count;
    device_create_info.ppEnabledExtensionNames = extensions;
    device_create_info.pNext = &features;

    result = vkCreateDevice(physical_device->handle, &device_create_info, g_vulkan_device.allocation_callbacks, &g_vulkan_device.logical_device.handle);
    ScratchEnd(scratch);
    if (result != VK_SUCCESS) {
        KERROR("[VulkanCreateDevice]: vkCreateDevice failed with %d", result);
        VulkanDestroyInstance();
        return false;
    }

    volkLoadDevice(g_vulkan_device.logical_device.handle);

    VulkanLogicalDevice* logical_device = &g_vulkan_device.logical_device;
    vkGetDeviceQueue(logical_device->handle, family_info.graphics_queue_index, 0, &logical_device->graphics_queue);
    vkGetDeviceQueue(logical_device->handle, family_info.present_queue_index, 0, &logical_device->present_queue);
    if (family_info.compute_queue_index != -1) {
        vkGetDeviceQueue(logical_device->handle, family_info.compute_queue_index, 0, &logical_device->compute_queue);
    }

    if (family_info.transfer_queue_index != -1) {
        vkGetDeviceQueue(logical_device->handle, family_info.transfer_queue_index, 0, &logical_device->transfer_queue);
    }

    ResourceManager = CreateVulkanResourceManager(arena, description->texture_capacity);
    g_vulkan_device.graphics_command_pool = ResourceManager->CreateCommandPool({
        .DebugName = "PrimaryGfxCmdPool",
        .QueueFamilyIndex = (u32)g_vulkan_device.physical_device.queue_family_info.graphics_queue_index,
        .Flags = COMMAND_POOL_CREATE_FLAGS_RESET_COMMAND_BUFFER_BIT,
    });

    g_vulkan_device.user_count = 1;
    return true;
}

// Destroys the device once the last renderer using it calls this
// Call after destroying your own Vulkan objects
static void VulkanDestroyDevice() {
    KASSERT(g_vulkan_device.user_count > 0);
    g_vulkan_device.user_count--;
    if (g_vulkan_device.user_count > 0) {
        return;
    }

    vkDeviceWaitIdle(g_vulkan_device.logical_device.handle);

    ResourceManager->Clear();
    DestroyVulkanResourceManager(ResourceManager);
    ResourceManager = nullptr;

    vkDestroyDevice(g_vulkan_device.logical_device.handle, g_vulkan_device.allocation_callbacks);
    KDEBUG("[VulkanDestroyDevice]: Destroyed VkDevice");

    VulkanDestroyInstance();
}

} // namespace kraft::r
