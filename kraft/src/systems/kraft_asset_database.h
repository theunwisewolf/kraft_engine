#pragma once

#include <core/kraft_core.h>

struct ufbx_scene;
struct ufbx_node;
struct ufbx_mesh;
struct ufbx_material;

namespace kraft {

enum TextureMapType : u8;

struct Geometry;
struct Material;
struct Texture;
struct MeshAsset;
struct TextureAsset;
struct SpriteAtlasAsset;
struct ArenaAllocator;

namespace r {
template <typename T> struct Handle;
}

KRAFT_API struct AssetDatabase {
    static void Init();
    static void Shutdown();
    static MeshAsset* LoadMesh(ArenaAllocator* arena, String8 path);
    static TextureAsset* LoadTexture(ArenaAllocator* arena, String8 path);
    static SpriteAtlasAsset* LoadSpriteAtlas(ArenaAllocator* arena, String8 path);
    static SpriteAtlasAsset** GetLoadedSpriteAtlases(u32* out_count);
};

} // namespace kraft