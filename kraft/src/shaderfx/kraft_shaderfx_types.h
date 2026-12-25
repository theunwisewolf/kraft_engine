#pragma once

// The first 4 bytes of a .bkfx file ("KFX2"); change it whenever the format changes, so older files aren't misread
#define KRAFT_SHADERFX_FORMAT 0x3258464B

namespace kraft::shaderfx {

struct VertexAttribute
{
    u16               location = 0;
    u16               binding = 0;
    u16               offset = 0;
    r::ShaderDataType format = r::ShaderDataType::Invalid();
};

struct VertexInputBinding
{
    u16                      binding = 0;
    u16                      stride = 0;
    r::VertexInputRate::Enum input_rate = r::VertexInputRate::Count;
};

struct VertexLayoutDefinition
{
    String8             name;
    VertexAttribute*    attributes;
    u32                 attribute_count;
    VertexInputBinding* input_bindings;
    u32                 input_binding_count;
};

struct ResourceBinding
{
    String8               name;
    u16                   set = 0;
    u16                   binding = 0;
    u16                   size = 0;
    i16                   parent_index = -1; // If this is a uniform buffer, index into the actual buffer
    r::ResourceType::Enum type;
    r::ShaderStageFlags   stage;
};

namespace ResourceBindingType {
enum Enum
{
    Local,
    Global,
};
}

struct ResourceBindingsDefinition
{
    String8          name;
    u32              binding_count;
    ResourceBinding* bindings;
};

struct ShaderCodeFragment
{
    String8 name;
    String8 code;
};

struct RenderStateDefinition
{
    String8                name;
    r::CullModeFlags::Enum cull_mode;
    r::CompareOp::Enum     z_test_op;
    bool                   z_write_enable;
    bool                   blend_enable;
    r::BlendState          blend_mode;
    r::PolygonMode::Enum   polygon_mode;
    f32                    line_width;
};

struct ConstantBufferEntry
{
    String8             name;
    r::ShaderStageFlags stage;
    r::ShaderDataType   type;
};

struct ConstantBufferDefinition
{
    String8              name;
    u32                  field_count;
    ConstantBufferEntry* fields;
};

struct UniformBufferEntry
{
    String8           name;
    r::ShaderDataType type;
};

struct UniformBufferDefinition
{
    String8             name;
    u32                 field_count;
    UniformBufferEntry* fields;
};

struct VariantDefinition
{
    struct ShaderDefinition
    {
        r::ShaderStageFlags stage;
        ShaderCodeFragment  code_fragment;
    };

    String8                           name;
    const RenderStateDefinition*      render_state;
    const VertexLayoutDefinition*     vertex_layout;
    const ResourceBindingsDefinition* resources;
    const ConstantBufferDefinition*   contant_buffers;
    u32                               shader_stage_count;
    ShaderDefinition*                 shader_stages;
    bool                              has_color_output = true;
    bool                              has_depth_output = true;
    u8                                msaa_samples = 0; // 0 = inherit from swapchain, 1/2/4/8 = override
};

struct ShaderEffect
{
    String8 name;

    // Path of the .kfx source
    // The parser reads it from its input
    // LoadShaderFX rebuilds it from the folder of the .bkfx it loaded
    String8 resource_path;

    // Bytes from one material to the next in the materials buffer, which is the size of the shader's GLSL struct
    u32 material_size;

    u32 vertex_layout_count;
    u32 local_resource_count;
    u32 global_resource_count;
    u32 constant_buffer_count;
    u32 uniform_buffer_count;
    u32 storage_buffer_count;
    u32 render_state_count;
    u32 code_fragment_count;
    u32 variant_count;

    RenderStateDefinition*      render_states;
    VertexLayoutDefinition*     vertex_layouts;
    ResourceBindingsDefinition* local_resources;
    ResourceBindingsDefinition* global_resources;
    ConstantBufferDefinition*   constant_buffers;
    UniformBufferDefinition*    uniform_buffers;
    UniformBufferDefinition*    storage_buffers;
    ShaderCodeFragment*         code_fragments;
    VariantDefinition*          variants;
};

} // namespace kraft::shaderfx
