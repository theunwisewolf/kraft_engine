#pragma once

#include "renderer/kraft_renderer_types.h"
#include "shaderfx/kraft_shaderfx_types.h"

#define KRAFT_MATERIAL_NAME_MAX_LENGTH 256
#define KRAFT_GEOMETRY_NAME_MAX_LENGTH 256
#define KRAFT_MATERIAL_MAX_INSTANCES 128

namespace kraft {

typedef u32 ResourceID;

struct Material;

struct ShaderUniform
{
    u32                         Location;
    u32                         Offset;
    u32                         Stride;
    r::ShaderDataType           DataType;
    r::ShaderUniformScope::Enum Scope;
};

struct Shader
{
    ResourceID             id;
    String8                path;
    shaderfx::ShaderEffect effect;
    Array<ShaderUniform>   uniform_cache;
    FlatHashMap<u64, u32>  uniform_cache_mapping;

    // One per variant in effect; null if loading it again failed
    r::Handle<r::Pipeline>* pipelines;
    u32                     pipeline_count;
};

#define MATERIAL_PROPERTY_SET(Type)                                                                                                                                                                    \
    KRAFT_INLINE void Set(Type Val) {                                                                                                                                                                  \
        MemCpy(this->Memory, (void*)&Val, sizeof(Type));                                                                                                                                               \
    }
#define MATERIAL_PROPERTY_CONSTRUCTOR(Type)                                                                                                                                                            \
    KRAFT_INLINE MaterialProperty(u32 Index, Type Val) {                                                                                                                                               \
        this->UniformIndex = Index;                                                                                                                                                                    \
        MemCpy(this->Memory, (void*)&Val, sizeof(Type));                                                                                                                                               \
    }
#define MATERIAL_PROPERTY_OPERATOR(Type)                                                                                                                                                               \
    KRAFT_INLINE MaterialProperty* operator=(Type Val) {                                                                                                                                               \
        MemCpy(this->Memory, (void*)&Val, sizeof(Type));                                                                                                                                               \
        return this;                                                                                                                                                                                   \
    }
#define MATERIAL_PROPERTY_SETTERS(Type)                                                                                                                                                                \
    MATERIAL_PROPERTY_CONSTRUCTOR(Type)                                                                                                                                                                \
    MATERIAL_PROPERTY_OPERATOR(Type)                                                                                                                                                                   \
    MATERIAL_PROPERTY_SET(Type)

struct MaterialProperty
{
    union
    {
        Mat4f              Mat4fValue;
        Vec4f              Vec4fValue;
        Vec3f              Vec3fValue;
        Vec2f              Vec2fValue;
        f32                f32Value;
        f64                Float64Value;
        u8                 UInt8Value;
        u16                UInt16Value;
        u32                u32Value;
        u64                UInt64Value;
        r::Handle<Texture> TextureValue;

        char Memory[128];
    };

    // Index of the uniform in the shader uniform cache
    u16 UniformIndex;
    u16 Size = 0;
    u8  SamplerIndex = 0; // Index into global sampler array (packed into upper 4 bits of texture ID)

    MaterialProperty() {
        MemSet(Memory, 0, sizeof(Memory));
    }

    MATERIAL_PROPERTY_SETTERS(Mat4f);
    MATERIAL_PROPERTY_SETTERS(Vec4f);
    MATERIAL_PROPERTY_SETTERS(Vec3f);
    MATERIAL_PROPERTY_SETTERS(Vec2f);
    MATERIAL_PROPERTY_SETTERS(f32);
    MATERIAL_PROPERTY_SETTERS(f64);
    MATERIAL_PROPERTY_SETTERS(u8);
    MATERIAL_PROPERTY_SETTERS(u16);
    MATERIAL_PROPERTY_SETTERS(u32);
    MATERIAL_PROPERTY_SETTERS(u64);
    MATERIAL_PROPERTY_SETTERS(r::Handle<Texture>);

    template <typename T> T Get() const {
        return *((T*)(&Memory[0]));
    }
};

#undef MATERIAL_PROPERTY_SET
#undef MATERIAL_PROPERTY_CONSTRUCTOR
#undef MATERIAL_PROPERTY_OPERATOR
#undef MATERIAL_PROPERTY_SETTERS

struct Material
{
    ResourceID                         id;
    String8                            name;
    String8                            asset_path;
    FlatHashMap<u64, MaterialProperty> properties;

    // Reference to the underlying shader
    Shader* shader;

    // Where its properties are in the materials buffer: the index its shader reads it at, and the shader's material_size
    u32 buffer_index;
    u32 buffer_size;
};

struct Geometry
{
    ResourceID          ID;
    r::GeometryDrawData DrawData;
};

} // namespace kraft