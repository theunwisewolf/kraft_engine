#pragma once

#include <core/kraft_core.h>

namespace kraft {

struct Window;
struct EngineConfig;

bool CreateEngine(const EngineConfig* config);
void DestroyEngine();

} // namespace kraft

// --------------
// GUI Only Code
// --------------

#if defined(KRAFT_GUI_APP)
namespace kraft {

struct WindowOptions;
struct RendererOptions;

Window* CreateWindow(const WindowOptions& Opts);
Window* CreateWindow(String Title, u32 Width, u32 Height);
void    DestroyWindow(Window* Window);

namespace r {
struct RendererFrontend;
}

// Creates the renderer and the systems that draw with it: textures, materials, geometry and shaders
// Returns null when the graphics API can't start, such as on a machine without a Vulkan driver
r::RendererFrontend* CreateRenderer(const RendererOptions& Opts);
void                 DestroyRenderer(r::RendererFrontend* Instance);

} // namespace kraft
#endif