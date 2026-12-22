#include "kraft_asset_database.h"

#if USE_ASSIMP
#include <assimp/cimport.h>
#include <assimp/matrix4x4.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#else
#include <ufbx/ufbx.h>
#endif

#include <containers/kraft_array.h>
#include <containers/kraft_hashmap.h>
#include <core/kraft_asserts.h>
#include <core/kraft_hash.h>
#include <core/kraft_lexer.h>
#include <core/kraft_log.h>
#include <core/kraft_memory.h>
#include <platform/kraft_filesystem.h>

// TODO: REMOVE
#include <core/kraft_base_includes.h>

#include <renderer/kraft_renderer_types.h>
#include <systems/kraft_geometry_system.h>
#include <systems/kraft_texture_system.h>

#include <resources/kraft_resource_types.h>
#include <systems/kraft_asset_types.h>

#define CGLTF_IMPLEMENTATION
#include <cgltf/cgltf.h>

namespace kraft {

static constexpr u16 MAX_SPRITE_ATLASES = 32;

struct AssetDatabaseStateT {
    Asset* Assets;
    u64 assets_count;
    MeshAsset* Meshes;
    u16 MeshCount = 0;

    SpriteAtlasAsset* sprite_atlases[MAX_SPRITE_ATLASES];
    u16 sprite_atlas_count = 0;
};

static MemoryBlock AssetDatabaseMemory;
static AssetDatabaseStateT* AssetDatabaseStatePtr;

void AssetDatabase::Init() {
    const u64 MaxAssets = 256;
    const u64 MaxMeshes = 1024;
    u64 MemoryRequirement = sizeof(AssetDatabaseStateT) + (MaxAssets * sizeof(Asset)) + (MaxMeshes * sizeof(MeshAsset));
    AssetDatabaseMemory = MallocBlock(MemoryRequirement, MEMORY_TAG_ASSET_DB, true);
    AssetDatabaseStatePtr = (AssetDatabaseStateT*)AssetDatabaseMemory.Data;
    new (AssetDatabaseStatePtr) AssetDatabaseStateT;

    AssetDatabaseStatePtr->Assets = (Asset*)(AssetDatabaseMemory.Data + sizeof(AssetDatabaseStateT));
    AssetDatabaseStatePtr->assets_count = 0;
    AssetDatabaseStatePtr->Meshes = (MeshAsset*)(AssetDatabaseMemory.Data + sizeof(AssetDatabaseStateT) + (MaxAssets * sizeof(Asset)));
}

void AssetDatabase::Shutdown() {
    kraft::FreeBlock(AssetDatabaseMemory);
}

#if USE_ASSIMP
void AssetDatabase::LoadAIMaterialTextures(const MeshAsset& base_mesh, MeshT& out, aiMaterial* material, int type, TextureMapType map_type) {
    for (unsigned int i = 0; i < material->GetTextureCount((aiTextureType)type); i++) {
        aiString TexturePath;
        material->GetTexture((aiTextureType)type, i, &TexturePath);

        Handle<Texture> LoadedTexture = TextureSystem::AcquireTexture(base_mesh.Directory + "/" + TexturePath.C_Str());
        if (LoadedTexture.IsInvalid()) {
            KERROR("[AssetDatabase::LoadMesh]: Failed to load texture %s", TexturePath.C_Str());
            continue;
        }

        out.Textures.Push(LoadedTexture);
    }
}

void AssetDatabase::ProcessAIMesh(MeshAsset& base_mesh, MeshT& out, aiMesh* mesh, const aiScene* scene) {
    Array<Vertex3D> Vertices;
    Array<u32> Indices;

    for (u32 i = 0; i < mesh->mNumVertices; i++) {
        Vertex3D Vertex = {};

        Vertex.Position.x = mesh->mVertices[i].x;
        Vertex.Position.y = mesh->mVertices[i].y;
        Vertex.Position.z = mesh->mVertices[i].z;

        if (mesh->HasNormals()) {
            Vertex.Normal.x = mesh->mNormals[i].x;
            Vertex.Normal.y = mesh->mNormals[i].y;
            Vertex.Normal.z = mesh->mNormals[i].z;
        }

        // texture coordinates
        if (mesh->mTextureCoords[0]) {
            // a vertex can contain up to 8 different texture coordinates. We thus make the assumption that we won't
            // use models where a vertex can have multiple texture coordinates so we always take the first set (0).
            Vertex.UV.x = mesh->mTextureCoords[0][i].x;
            Vertex.UV.y = mesh->mTextureCoords[0][i].y;

            if (mesh->HasTangentsAndBitangents()) {
                Vertex.Tangent.x = mesh->mTangents[i].x;
                Vertex.Tangent.y = mesh->mTangents[i].y;
                Vertex.Tangent.z = mesh->mTangents[i].z;
                Vec3f B = {mesh->mBitangents[i].x, mesh->mBitangents[i].y, mesh->mBitangents[i].z};
                Vec3f computed_B = Cross(Vertex.Normal, Vec3f{Vertex.Tangent.x, Vertex.Tangent.y, Vertex.Tangent.z});
                Vertex.Tangent.w = Dot(computed_B, B) < 0.0f ? -1.0f : 1.0f;
            } else {
                Vertex.Tangent = Vec4f{1.0f, 0.0f, 0.0f, 1.0f};
            }
        } else {
            Vertex.UV = kraft::Vec2fZero;
        }

        Vertices.Push(Vertex);
    }

    // now wak through each of the mesh's faces (a face is a mesh its triangle) and retrieve the corresponding vertex indices.
    for (unsigned int i = 0; i < mesh->mNumFaces; i++) {
        aiFace Face = mesh->mFaces[i];
        for (unsigned int j = 0; j < Face.mNumIndices; j++)
            Indices.Push(Face.mIndices[j]);
    }

    aiMaterial* Material = scene->mMaterials[mesh->mMaterialIndex];

    this->LoadAIMaterialTextures(base_mesh, out, Material, aiTextureType_DIFFUSE, TEXTURE_MAP_TYPE_DIFFUSE);
    this->LoadAIMaterialTextures(base_mesh, out, Material, aiTextureType_SPECULAR, TEXTURE_MAP_TYPE_SPECULAR);
    this->LoadAIMaterialTextures(base_mesh, out, Material, aiTextureType_NORMALS, TEXTURE_MAP_TYPE_NORMAL);
    this->LoadAIMaterialTextures(base_mesh, out, Material, aiTextureType_HEIGHT, TEXTURE_MAP_TYPE_HEIGHT);

    kraft::GeometryData Geometry = {};
    Geometry.IndexCount = (u32)Indices.Size();
    Geometry.IndexSize = sizeof(u32);
    Geometry.Indices = Indices.Data();
    Geometry.VertexCount = (u32)Vertices.Size();
    Geometry.VertexSize = sizeof(Vertex3D);
    Geometry.Vertices = Vertices.Data();

    out.Geometry = kraft::GeometrySystem::AcquireGeometryWithData(Geometry);
}

void AssetDatabase::ProcessAINode(MeshAsset& base_mesh, aiNode* node, const aiScene* scene, const Mat4f& parent_transform) {
    Mat4f LocalTransform;
    LocalTransform[0][0] = node->mTransformation.a1;
    LocalTransform[0][1] = node->mTransformation.b1;
    LocalTransform[0][2] = node->mTransformation.c1;
    LocalTransform[0][3] = node->mTransformation.d1;

    LocalTransform[1][0] = node->mTransformation.a2;
    LocalTransform[1][1] = node->mTransformation.b2;
    LocalTransform[1][2] = node->mTransformation.c2;
    LocalTransform[1][3] = node->mTransformation.d2;

    LocalTransform[2][0] = node->mTransformation.a3;
    LocalTransform[2][1] = node->mTransformation.b3;
    LocalTransform[2][2] = node->mTransformation.c3;
    LocalTransform[2][3] = node->mTransformation.d3;

    LocalTransform[3][0] = node->mTransformation.a4;
    LocalTransform[3][1] = node->mTransformation.b4;
    LocalTransform[3][2] = node->mTransformation.c4;
    LocalTransform[3][3] = node->mTransformation.d4;

    Mat4f Transform = parent_transform * LocalTransform;

    for (unsigned int i = 0; i < node->mNumMeshes; i++) {
        aiMesh* Mesh = scene->mMeshes[node->mMeshes[i]];
        base_mesh.SubMeshes.Push(MeshT());
        MeshT& SubMesh = base_mesh.SubMeshes[base_mesh.SubMeshes.Length - 1];

        ProcessAIMesh(base_mesh, SubMesh, Mesh, scene);
        SubMesh.Transform = Transform;
    }

    // then do the same for each of its children
    for (unsigned int i = 0; i < node->mNumChildren; i++) {
        ProcessAINode(base_mesh, node->mChildren[i], scene, Transform);
    }
}
#else

#endif

static MeshAsset* LoadGLTFMesh(ArenaAllocator* arena, String8 path, MeshAsset* out_mesh);
MeshAsset* AssetDatabase::LoadMesh(ArenaAllocator* arena, String8 path) {
    // auto It = AssetDatabaseStatePtr->AssetsIndexMap.find(path);
    // if (It != AssetDatabaseStatePtr->AssetsIndexMap.end())
    // {
    //     return &AssetDatabaseStatePtr->Meshes[It->second];
    // }

    // for (i32 i = 0; i < AssetDatabaseStatePtr->assets_count; i++)
    // {
    //     if (StringEqual(AssetDatabaseStatePtr->Assets[i].)
    // }

    MeshAsset* mesh = &AssetDatabaseStatePtr->Meshes[AssetDatabaseStatePtr->MeshCount];
    mesh->Directory = fs::Dirname(arena, path);
    mesh->Filename = fs::Basename(arena, path);

    // GLTF
    if (StringEndsWith(path, S(".gltf")) || StringEndsWith(path, S(".glb"))) {
        KASSERT(LoadGLTFMesh(arena, path, mesh));
        return &AssetDatabaseStatePtr->Meshes[AssetDatabaseStatePtr->MeshCount++];
    }

#if USE_ASSIMP
    const struct aiScene* Scene =
        // aiImportFile(*Path, aiProcess_CalcTangentSpace | aiProcess_Triangulate | aiProcess_JoinIdenticalVertices | aiProcess_SortByPType);
        aiImportFile(*Path, aiProcess_Triangulate | aiProcess_JoinIdenticalVertices);

    // If the import failed, report it
    if (nullptr == Scene || Scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE || !Scene->mRootNode) {
        KERROR("[AssetDatabase::LoadMesh]: Failed to import asset. Error: %s", aiGetErrorString());
        return nullptr;
    }

    // The scene may contain more meshes, but we want to return the first one
    MeshAsset& Mesh = this->Meshes[this->MeshCount];
    Mesh.Directory = fs::Dirname(Path);
    Mesh.Filename = fs::Basename(Path);
    Mesh.SubMeshes.Reserve(Scene->mNumMeshes);

    this->ProcessAINode(Mesh, Scene->mRootNode, Scene, kraft::Mat4f(Identity));

    aiReleaseImport(Scene);
#else
    ufbx_load_opts Options = {0};
    Options.target_axes = ufbx_axes_right_handed_y_up;
    // Options.target_unit_meters = 1.0f;
    // Options.space_conversion = UFBX_SPACE_CONVERSION_MODIFY_GEOMETRY;
    Options.generate_missing_normals = true;
    ufbx_error UfbxError;
    ufbx_scene* scene = ufbx_load_file_len((char*)path.ptr, path.count, &Options, &UfbxError);

    if (!scene) {
        KERROR("[AssetDatabase::LoadMesh]: Failed to import asset. Error: %s", UfbxError.description.data);
        return nullptr;
    }

    mesh->SubMeshes.Reserve(scene->meshes.count);

    Array<i32> node_to_mesh_instance_mapping(scene->nodes.count, -1);
    Array<r::Vertex3D> vertices;
    Array<u32> indices;
    Array<u32> triangle_indices;
    for (int i = 0; i < scene->meshes.count; i++) {
        ufbx_mesh* ufbx_mesh = scene->meshes[i];
        if (ufbx_mesh->instances.count == 0)
            continue;

        u32 max_triangles = 0;
        for (int PartIdx = 0; PartIdx < ufbx_mesh->material_parts.count; PartIdx++) {
            ufbx_mesh_part* Part = &ufbx_mesh->material_parts.data[PartIdx];
            if (Part->num_triangles == 0)
                continue;

            max_triangles = kraft::math::Max(max_triangles, (u32)Part->num_triangles);
        }

        u32 max_indices = ufbx_mesh->max_face_triangles * 3;
        vertices.Resize(max_triangles * 3);
        triangle_indices.Resize(max_indices);
        for (u64 part_idx = 0; part_idx < ufbx_mesh->material_parts.count; part_idx++) {
            u32 num_indices = 0;
            ufbx_mesh_part* ufbx_mesh_part = &ufbx_mesh->material_parts.data[part_idx];
            if (ufbx_mesh_part->num_triangles == 0)
                continue;

            for (u32 face_idx = 0; face_idx < ufbx_mesh_part->num_faces; face_idx++) {
                ufbx_face ufbx_face = ufbx_mesh->faces.data[ufbx_mesh_part->face_indices.data[face_idx]];
                u32 num_triangles = ufbx_triangulate_face(triangle_indices.Data(), max_indices, ufbx_mesh, ufbx_face);
                for (u32 triangle_idx = 0; triangle_idx < num_triangles * 3; triangle_idx++) {
                    u32 index = triangle_indices[triangle_idx];
                    ufbx_vec3 position = ufbx_get_vertex_vec3(&ufbx_mesh->vertex_position, index);
                    r::Vertex3D& vertex = vertices[num_indices];
                    vertex.Position.x = position.x;
                    vertex.Position.y = position.y;
                    vertex.Position.z = position.z;

                    ufbx_vec3 Normal = ufbx_get_vertex_vec3(&ufbx_mesh->vertex_normal, index);
                    vertex.Normal.x = Normal.x;
                    vertex.Normal.y = Normal.y;
                    vertex.Normal.z = Normal.z;

                    if (ufbx_mesh->vertex_uv.exists) {
                        ufbx_vec2 UV = ufbx_get_vertex_vec2(&ufbx_mesh->vertex_uv, index);
                        vertex.UV.x = UV.x;
                        vertex.UV.y = UV.y;
                    } else {
                        vertex.UV = kraft::Vec2fZero;
                    }

                    if (ufbx_mesh->vertex_tangent.exists) {
                        ufbx_vec3 tangent = ufbx_get_vertex_vec3(&ufbx_mesh->vertex_tangent, index);
                        vertex.Tangent.x = (float)tangent.x;
                        vertex.Tangent.y = (float)tangent.y;
                        vertex.Tangent.z = (float)tangent.z;

                        // Compute bitangent sign: sign = dot(cross(N, T), B)
                        float sign = 1.0f;
                        if (ufbx_mesh->vertex_bitangent.exists) {
                            ufbx_vec3 bitangent = ufbx_get_vertex_vec3(&ufbx_mesh->vertex_bitangent, index);
                            Vec3f B = Vec3f((float)bitangent.x, (float)bitangent.y, (float)bitangent.z);
                            Vec3f T = Vec3f((float)tangent.x, (float)tangent.y, (float)tangent.z);
                            Vec3f computed_B = Cross(vertex.Normal, T);
                            sign = Dot(computed_B, B) < 0.0f ? -1.0f : 1.0f;
                        }
                        vertex.Tangent.w = sign;
                    } else {
                        vertex.Tangent = Vec4f{1.0f, 0.0f, 0.0f, 1.0f};
                    }

                    num_indices++;
                }
            }

            indices.Clear();
            indices.Reserve(num_indices);
            ufbx_vertex_stream streams[1];
            u64 num_streams = 1;

            streams[0].data = vertices.Data();
            streams[0].vertex_count = num_indices;
            streams[0].vertex_size = sizeof(r::Vertex3D);
            ufbx_error error;
            u32 num_vertices = ufbx_generate_indices(streams, num_streams, indices.Data(), num_indices, NULL, &error);
            if (error.type != UFBX_ERROR_NONE) {
                char error_str_buf[1024] = {0};
                ufbx_format_error(error_str_buf, sizeof(error_str_buf), &error);
                KERROR("Failed to generate index buffer %s", error_str_buf);

                ufbx_free_scene(scene);
                return nullptr;
            }

            GeometryData geometry = {};
            geometry.IndexCount = num_indices;
            geometry.IndexSize = sizeof(u32);
            geometry.Indices = indices.Data();
            geometry.VertexCount = num_vertices;
            geometry.VertexSize = sizeof(r::Vertex3D);
            geometry.Vertices = vertices.Data();

            for (int j = 0; j < ufbx_mesh->instances.count; j++) {
                ufbx_node* ufbx_node = ufbx_mesh->instances[j];
                node_to_mesh_instance_mapping[ufbx_node->typed_id] = mesh->SubMeshes.Length;

                mesh->SubMeshes.Push(MeshT());
                MeshT& SubMesh = mesh->SubMeshes[mesh->SubMeshes.Length - 1];
                SubMesh.Geometry = GeometrySystem::AcquireGeometryWithData(geometry);

                if (ufbx_mesh_part->index < ufbx_mesh->materials.count) {
                    ufbx_material* ufbx_material = ufbx_mesh->materials[ufbx_mesh_part->index];
                    ufbx_texture* ufbx_texture = ufbx_material->pbr.base_color.texture;
                    if (ufbx_texture) {
                        r::Handle<Texture> texture = TextureSystem::AcquireTexture(String8FromPtrAndLength((u8*)ufbx_texture->filename.data, ufbx_texture->filename.length));
                        if (texture.IsInvalid()) {
                            KERROR("[AssetDatabase::LoadMesh]: Failed to load texture %s", ufbx_texture->filename.data);
                            continue;
                        }

                        SubMesh.Textures.Push(texture);
                    }
                }
            }
        }
    }

    // Update the node hierarchy
    mesh->NodeHierarchy.Resize(scene->nodes.count);
    for (int node_idx = 0; node_idx < scene->nodes.count; node_idx++) {
        MeshAsset::Node& this_node = mesh->NodeHierarchy[node_idx];
        ufbx_node* ufbx_node = scene->nodes[node_idx];
        MemCpy(this_node.Name, ufbx_node->name.data, sizeof(this_node.Name));

        if (ufbx_node->parent) {
            MeshAsset::Node& parent = mesh->NodeHierarchy[ufbx_node->parent->typed_id];
            Mat4f local_transform;
            local_transform[0][0] = ufbx_node->node_to_parent.m00;
            local_transform[0][1] = ufbx_node->node_to_parent.m10;
            local_transform[0][2] = ufbx_node->node_to_parent.m20;
            local_transform[0][3] = 0;
            local_transform[1][0] = ufbx_node->node_to_parent.m01;
            local_transform[1][1] = ufbx_node->node_to_parent.m11;
            local_transform[1][2] = ufbx_node->node_to_parent.m21;
            local_transform[1][3] = 0;
            local_transform[2][0] = ufbx_node->node_to_parent.m02;
            local_transform[2][1] = ufbx_node->node_to_parent.m12;
            local_transform[2][2] = ufbx_node->node_to_parent.m22;
            local_transform[2][3] = 0;
            local_transform[3][0] = ufbx_node->node_to_parent.m03;
            local_transform[3][1] = ufbx_node->node_to_parent.m13;
            local_transform[3][2] = ufbx_node->node_to_parent.m23;
            local_transform[3][3] = 1;

            this_node.WorldTransform = local_transform * parent.WorldTransform;
            // ThisNode.WorldTransform = Parent.WorldTransform * LocalTransform;
            // ThisNode.WorldTransform = kraft::ScaleMatrix(kraft::Vec3f{20.0f, 20.0f, 20.0f}) * ThisNode.WorldTransform;
            this_node.ParentNodeIdx = ufbx_node->parent->typed_id;
        } else {
            // ThisNode.WorldTransform = kraft::Mat4f(Identity) * kraft::ScaleMatrix(kraft::Vec3f{20.0f, 20.0f, 20.0f});
            this_node.WorldTransform = kraft::Mat4f(Identity);
            this_node.ParentNodeIdx = -1;
        }

        if (ufbx_node->mesh) {
            KASSERT(node_to_mesh_instance_mapping[ufbx_node->typed_id] != -1);
            i32 mesh_idx = node_to_mesh_instance_mapping[ufbx_node->typed_id];
            MeshT& submesh = mesh->SubMeshes[mesh_idx];
            submesh.Transform = this_node.WorldTransform;
            this_node.MeshIdx = mesh_idx;
            submesh.NodeIdx = node_idx;
        } else {
            this_node.MeshIdx = -1;
        }
    }

    ufbx_free_scene(scene);
#endif

    return &AssetDatabaseStatePtr->Meshes[AssetDatabaseStatePtr->MeshCount++];
}

static MeshAsset* LoadGLTFMesh(ArenaAllocator* arena, String8 path, MeshAsset* out_mesh) {
    cgltf_options options = {};
    cgltf_data* data = nullptr;

    TempArena scratch = ScratchBegin(&arena, 1);
    buffer file_buf = fs::ReadAllBytes(scratch.arena, path);

    cgltf_result result = cgltf_parse(&options, file_buf.ptr, file_buf.count, &data);
    // cgltf_result result = cgltf_parse_file(&options, path.str, &data);

    if (result != cgltf_result_success) {
        const char* error_strings[] = {
            "cgltf_result_success",
            "cgltf_result_data_too_short",
            "cgltf_result_unknown_format",
            "cgltf_result_invalid_json",
            "cgltf_result_invalid_gltf",
            "cgltf_result_invalid_options",
            "cgltf_result_file_not_found",
            "cgltf_result_io_error",
            "cgltf_result_out_of_memory",
            "cgltf_result_legacy_gltf",
            "cgltf_result_max_enum"
        };

        KERROR("Failed to load GLTF model! Error Code = %s", error_strings[result]);
        ScratchEnd(scratch);
        return nullptr;
    }

    char path_cstr[512];
    MemCpy(path_cstr, path.ptr, path.count);
    path_cstr[path.count] = '\0';

    result = cgltf_load_buffers(&options, data, path_cstr);
    if (result != cgltf_result_success) {
        cgltf_free(data);
        ScratchEnd(scratch);
        return nullptr;
    }

    for (cgltf_size mesh_idx = 0; mesh_idx < data->meshes_count; mesh_idx++) {
        cgltf_mesh* mesh = &data->meshes[mesh_idx];
        for (cgltf_size primitive_idx = 0; primitive_idx < mesh->primitives_count; primitive_idx++) {
            cgltf_primitive* primitive = &mesh->primitives[primitive_idx];
            if (primitive->type != cgltf_primitive_type_triangles) {
                continue;
            }

            cgltf_accessor* position_accessor = NULL;
            cgltf_accessor* uv_accessor = NULL;
            cgltf_accessor* normal_accessor = NULL;
            cgltf_accessor* tangent_accessor = NULL;

            for (cgltf_size attribute_idx = 0; attribute_idx < primitive->attributes_count; attribute_idx++) {
                cgltf_attribute* attribute = &primitive->attributes[attribute_idx];
                switch (attribute->type) {
                case cgltf_attribute_type_position: position_accessor = attribute->data; break;
                case cgltf_attribute_type_texcoord: uv_accessor = attribute->data; break;
                case cgltf_attribute_type_normal:   normal_accessor = attribute->data; break;
                case cgltf_attribute_type_tangent:  tangent_accessor = attribute->data; break;
                default:                            break;
                }
            }

            KASSERT(position_accessor);

            u64 arena_pos = ArenaPosition(arena);
            u32 vertex_count = position_accessor->count;
            r::Vertex3D* vertices = ArenaPushArray(arena, r::Vertex3D, vertex_count);
            for (cgltf_size i = 0; i < vertex_count; i++) {
                r::Vertex3D* vertex = &vertices[i];
                cgltf_accessor_read_float(position_accessor, i, vertex->Position._data, 3);

                if (uv_accessor) {
                    cgltf_accessor_read_float(uv_accessor, i, vertex->UV._data, 2);
                }

                if (normal_accessor) {
                    cgltf_accessor_read_float(normal_accessor, i, vertex->Normal._data, 3);
                }

                if (tangent_accessor) {
                    cgltf_accessor_read_float(tangent_accessor, i, vertex->Tangent._data, 4);
                } else {
                    vertex->Tangent = Vec4f{1.0f, 0.0f, 0.0f, 1.0f};
                }
            }

            u32* indices = nullptr;
            u32 index_count = 0;
            if (primitive->indices) {
                index_count = primitive->indices->count;
                indices = ArenaPushArray(arena, u32, index_count);
                for (cgltf_size i = 0; i < index_count; i++) {
                    indices[i] = (u32)cgltf_accessor_read_index(primitive->indices, i);
                }
            }

            GeometryData geometry{
                .VertexCount = vertex_count,
                .IndexCount = index_count,
                .VertexSize = sizeof(r::Vertex3D),
                .IndexSize = sizeof(u32),
                .Vertices = vertices,
                .Indices = (void*)indices,
            };

            MeshT submesh = {};
            submesh.Geometry = GeometrySystem::AcquireGeometryWithData(geometry);
            submesh.Transform = Mat4f(Identity);

            ArenaPopToPosition(arena, arena_pos);

            out_mesh->SubMeshes.Push(submesh);
        }
    }

    cgltf_free(data);
    ScratchEnd(scratch);
    return out_mesh;
}

const SpriteRect* SpriteAtlasAsset::Get(String8 name) const {
    u64 key = FNV1AHashBytes(name);
    auto it = this->sprites.find(key);
    if (it != this->sprites.end()) {
        return &it->second;
    }

    return nullptr;
}

SpriteAtlasAsset* AssetDatabase::LoadSpriteAtlas(ArenaAllocator* arena, String8 path) {
    TempArena scratch = ScratchBegin(&arena, 1);
    buffer file_buf = fs::ReadAllBytes(scratch.arena, path);
    if (!file_buf.ptr) {
        KERROR("[AssetDatabase::LoadSpriteAtlas]: Failed to read file '%S'", path);
        ScratchEnd(scratch);
        return nullptr;
    }

    Lexer lexer = {};
    lexer.Create(String8FromPtrAndLength(file_buf.ptr, file_buf.count));

    SpriteAtlasAsset* atlas = ArenaPush(arena, SpriteAtlasAsset);
    new (atlas) SpriteAtlasAsset;
    atlas->path = StringCopy(arena, path);

    // Derive directory from path for resolving relative texture filenames
    u64 last_slash = 0;
    for (u64 i = 0; i < path.count; i++) {
        if (path.str[i] == '/' || path.str[i] == '\\')
            last_slash = i + 1;
    }

    String8 directory = {.ptr = path.ptr, .count = last_slash};

    LexerToken token = {};

    // Parse header fields: texture, atlas_size, sprite_count
    bool found_atlas_size = false;
    String8 texture_filename = {};
    while (lexer.NextToken(&token) == LEXER_ERROR_NONE && token.type != TokenType::TOKEN_TYPE_END_OF_STREAM) {
        if (token.type == TokenType::TOKEN_TYPE_IDENTIFIER) {
            if (token.MatchesKeyword(S("texture"))) {
                LexerToken tex_token;
                lexer.NextToken(&tex_token);
                texture_filename = tex_token.text;
            } else if (token.MatchesKeyword(S("atlas_size"))) {
                LexerToken w_token, h_token;
                lexer.NextToken(&w_token);
                lexer.NextToken(&h_token);
                atlas->atlas_width = (u16)w_token.float_value;
                atlas->atlas_height = (u16)h_token.float_value;
                found_atlas_size = true;
            } else if (token.MatchesKeyword(S("sprite_count"))) {
                LexerToken count_token;
                lexer.NextToken(&count_token);
                atlas->sprite_count = (u32)count_token.float_value;
            }
        }

        // Stop parsing header when we hit the first string (sprite entry)
        if (token.type == TokenType::TOKEN_TYPE_STRING)
            break;
    }

    if (!found_atlas_size) {
        KERROR("[AssetDatabase::LoadSpriteAtlas]: Missing atlas_size in '%S'", path);
        ScratchEnd(scratch);
        return nullptr;
    }

    // Load texture
    if (texture_filename.count > 0) {
        String8 texture_path = StringFormat(scratch.arena, "%S%S", directory, texture_filename);
        atlas->texture = TextureSystem::AcquireTexture(texture_path);
    }

    if (atlas->texture.IsInvalid()) {
        KWARN("[AssetDatabase::LoadSpriteAtlas]: Could not load texture for atlas '%S'", path);
    }

    f32 inv_w = 1.0f / (f32)atlas->atlas_width;
    f32 inv_h = 1.0f / (f32)atlas->atlas_height;

    // Parse sprite entries: "name" x y w h
    // The header loop already consumed the first string token, so process it here
    u32 loaded_count = 0;
    bool have_first = (token.type == TokenType::TOKEN_TYPE_STRING);
    while (true) {
        if (!have_first) {
            if (lexer.NextToken(&token) != LEXER_ERROR_NONE || token.type == TokenType::TOKEN_TYPE_END_OF_STREAM)
                break;
            if (token.type != TokenType::TOKEN_TYPE_STRING)
                continue;
        }

        have_first = false;

        String8 sprite_name = StringCopy(arena, token.text);

        LexerToken x_token, y_token, w_token, h_token;
        lexer.NextToken(&x_token);
        lexer.NextToken(&y_token);
        lexer.NextToken(&w_token);
        lexer.NextToken(&h_token);

        u16 px = (u16)x_token.float_value;
        u16 py = (u16)y_token.float_value;
        u16 pw = (u16)w_token.float_value;
        u16 ph = (u16)h_token.float_value;

        SpriteRect rect = {
            .name = sprite_name,
            // Textures are flipped vertically by stbi on load, so flip Y UVs
            .uv_min = {(f32)px * inv_w, 1.0f - (f32)(py + ph) * inv_h},
            .uv_max = {(f32)(px + pw) * inv_w, 1.0f - (f32)py * inv_h},
            .pixel_x = px,
            .pixel_y = py,
            .pixel_w = pw,
            .pixel_h = ph,
        };

        u64 key = FNV1AHashBytes(sprite_name);
        atlas->sprites.insert_or_assign(key, rect);
        loaded_count++;
    }

    // If sprite_count wasn't in the header, use what we actually loaded
    if (atlas->sprite_count == 0) {
        atlas->sprite_count = loaded_count;
    }

    KINFO("[AssetDatabase::LoadSpriteAtlas]: Loaded %d sprites from '%S' (%dx%d)", atlas->sprite_count, path, atlas->atlas_width, atlas->atlas_height);

    KASSERT(AssetDatabaseStatePtr->sprite_atlas_count < MAX_SPRITE_ATLASES);
    AssetDatabaseStatePtr->sprite_atlases[AssetDatabaseStatePtr->sprite_atlas_count++] = atlas;

    ScratchEnd(scratch);
    return atlas;
}

SpriteAtlasAsset** AssetDatabase::GetLoadedSpriteAtlases(u32* out_count) {
    *out_count = AssetDatabaseStatePtr->sprite_atlas_count;
    return AssetDatabaseStatePtr->sprite_atlases;
}

} // namespace kraft
