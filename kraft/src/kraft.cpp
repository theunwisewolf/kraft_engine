#include "kraft.h"

#include <core/kraft_base_includes.h>
#include <containers/kraft_containers_includes.h>
#include <platform/kraft_platform_includes.h>
#include <resources/kraft_resource_types.h>
#include <renderer/kraft_renderer_includes.h>
#include <systems/kraft_systems_includes.h>
#include <shaders/includes/kraft_shader_includes.h>

#if defined(KRAFT_GUI_APP)
#include <world/kraft_world_includes.h>
#endif

#include <shaderfx/kraft_shaderfx_includes.h>

#if defined(KRAFT_GUI_APP)
#include <volk/volk.h>
#endif

#include <core/kraft_base_includes.cpp>
#include <containers/kraft_containers_includes.cpp>

#include <platform/kraft_platform_includes.cpp>
#include <shaderfx/kraft_shaderfx_includes.cpp>

#include <kraft_types.h>

#if defined(KRAFT_GUI_APP)

#include <systems/kraft_systems_includes.cpp>
#include <renderer/kraft_renderer_includes.cpp>
#include <world/kraft_world_includes.cpp>

#if defined(KRAFT_RENDER2D)
#include <render2d/kraft_render2d_includes.cpp>
#endif

// Vendor
#include <imgui/imgui_includes.h>

#include <imgui/imgui_includes.cpp>

#endif

namespace kraft {

bool CreateEngine(const EngineConfig* config) {
    return Engine::Init(config);
}

void DestroyEngine() {
    kraft::Engine::Destroy();
}

} // namespace kraft

#if defined(KRAFT_GUI_APP)

#include <renderer/kraft_renderer_frontend.h>

#undef CreateWindow

namespace kraft {

Window* CreateWindow(const WindowOptions& options) {
    return Platform::CreatePlatformWindow(&options);
}

Window* CreateWindow(String title, u32 width, u32 height) {
    return CreateWindow({
        .Title = title,
        .Width = width,
        .Height = height,
    });
}

void DestroyWindow(Window* window) {}

r::RendererFrontend* CreateRenderer(const RendererOptions& options) {
    auto instance = r::CreateRendererFrontend(&options);
    if (!instance) {
        KERROR("Failed to initialize renderer frontend");
        return nullptr;
    }

    AssetDatabase::Init();
    TextureSystem::Init(options.texture_cache_size);
    MaterialSystem::Init(options);
    GeometrySystem::Init({.MaxGeometriesCount = 256});
    ShaderSystem::Init(256);

    return instance;
}

void DestroyRenderer(r::RendererFrontend* instance) {
    ShaderSystem::Shutdown();
    GeometrySystem::Shutdown();
    MaterialSystem::Shutdown();
    TextureSystem::Shutdown();
    AssetDatabase::Shutdown();

    r::DestroyRendererFrontend(instance);
}
} // namespace kraft

#endif
