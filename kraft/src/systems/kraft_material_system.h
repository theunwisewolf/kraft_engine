#pragma once

#include <core/kraft_core.h>

namespace kraft::r {
template <typename> struct Handle;
} // namespace kraft::r

namespace kraft {

struct MaterialDataIntermediateFormat;
struct Material;
struct Texture;
struct RendererOptions;

struct MaterialReference {
    Material material;
    u32 ref_count;
};

struct MaterialSystemState {
    ArenaAllocator* arena;

    u16 max_materials_count;
    bool dirty = false;

    MaterialReference* material_references;
    u8* materials_buffer;
    u32 materials_buffer_size;
    // Up to the end of the last material
    u32 materials_buffer_used;
};

struct MaterialSystem {
    static void Init(const RendererOptions& options);
    static void Shutdown();

    static Material* GetDefaultMaterial();
    static Material* CreateMaterialFromFile(String8 path);
    static Material* CreateMaterialWithData(const MaterialDataIntermediateFormat& data);
    static void DestroyMaterial(String8 name);
    static void DestroyMaterial(Material* instance);

    static bool SetTexture(Material* instance, String8 key, String8 texture_path);
    static bool SetTexture(Material* instance, String8 key, r::Handle<Texture> texture);

    template <typename T> static bool SetProperty(Material* instance, String8 name, T value);

    // Gives a shader's materials new places when their size changed, which it can when the shader is loaded again
    // They keep their bytes, so properties added at the end start out as zero
    static void ResizeMaterials(const Shader* shader);

    static bool IsDirty();
    static void SetDirty(bool value);
    // The properties of every material, only as far as the buffer is used
    static String8 GetMaterialsBuffer();
};

} // namespace kraft