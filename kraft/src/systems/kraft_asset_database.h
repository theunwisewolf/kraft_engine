#pragma once

#include <core/kraft_core.h>

#if USE_ASSIMP
struct aiScene;
struct aiNode;
struct aiMesh;
struct aiMaterial;
#else
struct ufbx_scene;
struct ufbx_node;
struct ufbx_mesh;
struct ufbx_material;
#endif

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

private:
#if USE_ASSIMP
    void ProcessAINode(MeshAsset& base_mesh, aiNode* node, const aiScene* scene, const Mat4f& parent_transform);
    void ProcessAIMesh(MeshAsset& base_mesh, MeshT& out, aiMesh* mesh, const aiScene* scene);
    void LoadAIMaterialTextures(const MeshAsset& base_mesh, MeshT& out, aiMaterial* material, int type, TextureMapType map_type);
#endif
};

} // namespace kraft