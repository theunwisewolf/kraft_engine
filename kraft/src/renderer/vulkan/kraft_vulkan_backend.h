#pragma once

#include <core/kraft_core.h>

// Drivers usually make 2 to 4
#define KRAFT_VULKAN_MAX_SWAPCHAIN_IMAGES 8

namespace kraft {

struct Texture;
struct Shader;
struct ShaderUniform;
struct RendererOptions;
struct Geometry;
struct ArenaAllocator;
struct FrameCapture;

namespace r {

struct ShaderEffect;
struct VulkanContext;
struct CommandBuffer;
struct GraphicsFrame;
struct Buffer;
struct GPUDevice;

template <typename T> struct Handle;

struct VulkanRendererBackend
{
    static bool Init(ArenaAllocator* arena, RendererOptions* options);
    static bool Shutdown();
    static bool BeginFrame(GraphicsFrame* out_frame);
    static bool EndFrame(FrameCapture* capture);

    static void CreateRenderPipeline(Shader* shader);
    static void DestroyRenderPipeline(Shader* shader);

    static void ApplyGlobalShaderProperties(Shader* shader, Handle<Buffer> ubo_buffer, Handle<Buffer> materials_buffer);
    static void UpdateTextures(Handle<Texture>* textures, u64 texture_count);

    // Commands
    static void CmdSetCustomBuffer(Shader* shader, Handle<Buffer> buffer, u32 set_idx, u32 binding_idx);

    // Misc
    static VulkanContext* Context();

    static void SetDeviceData(GPUDevice* device);
};

struct ResourceManager* CreateVulkanResourceManager(ArenaAllocator* arena, u32 texture_capacity);
void                    DestroyVulkanResourceManager(struct ResourceManager* resource_manager);

} // namespace r

} // namespace kraft