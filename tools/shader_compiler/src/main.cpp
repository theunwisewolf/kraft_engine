#include "containers/kraft_array.h"
#include "platform/kraft_filesystem.h"
#include "platform/kraft_platform.h"
#include <kraft.h>

#include <kraft_types.h>

#include <shaderc/shaderc.h>
#include <vendor/spirv-reflect/spirv_reflect.h>

#include <core/kraft_base_includes.h>
#include <platform/kraft_platform_includes.h>
#include <renderer/kraft_renderer_types.h>
#include <shaderfx/kraft_shaderfx_includes.h>

#define SPIRV_REFLECT_CHECK(x)                                                                                                                                                                         \
    do {                                                                                                                                                                                               \
        if ((x) != SPV_REFLECT_RESULT_SUCCESS) {                                                                                                                                                       \
            fprintf(stderr, "Failed at line %d.\n", __LINE__);                                                                                                                                         \
            exit(1);                                                                                                                                                                                   \
        }                                                                                                                                                                                              \
    } while (0)

struct ApplicationState {};

#define KRAFT_VERTEX_DEFINE "VERTEX"
#define KRAFT_GEOMETRY_DEFINE "GEOMETRY"
#define KRAFT_FRAGMENT_DEFINE "FRAGMENT"
#define KRAFT_COMPUTE_DEFINE "COMPUTE"
#define KRAFT_SHADERFX_ENABLE_VAL "1"

using namespace kraft;

struct ShaderFxCompilerOpts {
    bool verbose = false;
    bool write_spirv_for_shaders = false;
    bool validate = true;
};

bool CompileShaderFX(ArenaAllocator* arena, String8 InputPath, String8 OutputPath, ShaderFxCompilerOpts compiler_opts);
bool CompileShaderFX(ArenaAllocator* arena, shaderfx::ShaderEffect* Shader, String8 OutputPath, ShaderFxCompilerOpts compiler_opts);

void SpirvErrorCallback(void* userdata, const char* error) {
    KERROR("Encountered an error %s", error);
}

bool CompileShaderFX(ArenaAllocator* arena, String8 input_path, String8 output_path, ShaderFxCompilerOpts compiler_opts) {
    KINFO("Compiling shaderfx %S", input_path);
    if (!fs::FileExists(input_path)) {
        return false;
    }

    TempArena scratch = ScratchBegin(&arena, 1);
    String8 file_buf = fs::ReadAllBytes(scratch.arena, input_path);

    // Normalize path separators so resource_path is consistent regardless of invocation
    String8 clean_input_path = fs::CleanPath(arena, input_path);

    Lexer lexer;
    lexer.Create(file_buf);
    shaderfx::ShaderFXParser Parser;
    Parser.Verbose = compiler_opts.verbose;

    shaderfx::ShaderEffect effect = {};
    if (!Parser.Parse(arena, clean_input_path, &lexer, &effect)) {
        KERROR("Parsing failed\nLine: %d\nColumn: %d\nError: %S", Parser.ErrorLine, Parser.ErrorColumn, Parser.error_str);
        ScratchEnd(scratch);
        return false;
    }

    bool result = CompileShaderFX(arena, &effect, output_path, compiler_opts);

    // Validate the effect
    if (result && compiler_opts.validate) {
        KINFO("Validating shaderfx %S", input_path);
        shaderfx::ShaderEffect written_effect;
        result = shaderfx::LoadShaderFX(scratch.arena, output_path, &written_effect) && shaderfx::ValidateShaderFX(&written_effect, &effect);
        if (!result) {
            KERROR("Validation failed!");
        }
    }

    ScratchEnd(scratch);

    return result;
}

u64 GetUniformBufferSize(shaderfx::UniformBufferDefinition* uniform_buffer) {
    u64 size_in_bytes = 0;
    for (i32 i = 0; i < uniform_buffer->field_count; i++) {
        size_in_bytes += r::ShaderDataType::SizeOf(uniform_buffer->fields[i].type);
    }

    return size_in_bytes;
}

static bool CheckBufferDefinition(shaderfx::ShaderEffect* shader, shaderfx::UniformBufferDefinition* buffers, u32 buffer_count, shaderfx::ResourceBinding* binding_def) {
    for (i32 i = 0; i < buffer_count; i++) {
        if (StringEqual(buffers[i].name, binding_def->name)) {
            // Check if the size is incorrect
            u64 expected_size = GetUniformBufferSize(&buffers[i]);
            binding_def->size = expected_size;

            // Update the parent index
            binding_def->parent_index = i;

            return true;
        }
    }

    KERROR("'%S' shader compilation failed with error: Missing BufferDefinition for '%S'.", shader->resource_path, binding_def->name);

    return false;
}

struct ShaderIncludeUserData {
    ArenaAllocator* arena;
    shaderfx::ShaderEffect* shader;
};

static shaderc_include_result* ShaderIncludeResolverFunction(void* userdata, const char* requested_src, int Type, const char* requesting_src, size_t include_depth) {
    ShaderIncludeUserData* include_data = (ShaderIncludeUserData*)userdata;
    ArenaAllocator* arena = include_data->arena;
    shaderfx::ShaderEffect* shader = include_data->shader;

    String8 shader_dir = fs::Dirname(arena, shader->resource_path);
    String8 included_filepath = fs::PathJoin(arena, shader_dir, String8FromCString((char*)requested_src));

    fs::FileHandle file;
    KASSERT(fs::OpenFile(included_filepath, fs::FILE_OPEN_MODE_READ, true, &file));
    u64 filesize = fs::GetFileSize(&file);
    u8* file_buf = ArenaPushArray(arena, u8, filesize);
    fs::ReadAllBytes(&file, &file_buf);

    shaderc_include_result* result = ArenaPush(arena, shaderc_include_result);
    result->content = (const char*)file_buf;
    result->content_length = filesize;

    String8 src_name = ArenaPushString8Copy(arena, included_filepath);
    result->source_name = (char*)src_name.ptr;
    result->source_name_length = src_name.count;

    return result;
}

static void ShaderIncludeResultReleaseFunction(void* user_data, shaderc_include_result* include_result) {}

bool VerifyResources(shaderfx::ShaderEffect* shader, shaderfx::ResourceBindingsDefinition* resources, u32 resource_count) {
    for (int i = 0; i < resource_count; i++) {
        shaderfx::ResourceBindingsDefinition* resource = &resources[i];
        for (int j = 0; j < resource->binding_count; j++) {
            if (resource->bindings[j].type == r::ResourceType::UniformBuffer) {
                if (false == CheckBufferDefinition(shader, shader->uniform_buffers, shader->uniform_buffer_count, &resource->bindings[j])) {
                    return false;
                }
            } else if (resource->bindings[j].type == r::ResourceType::StorageBuffer) {
                if (false == CheckBufferDefinition(shader, shader->storage_buffers, shader->storage_buffer_count, &resource->bindings[j])) {
                    return false;
                }
            }
        }
    }

    return true;
}

bool CompileShaderFX(ArenaAllocator* arena, shaderfx::ShaderEffect* shader, String8 output_path, ShaderFxCompilerOpts compiler_opts) {
    // Basic verification
    if (!VerifyResources(shader, shader->local_resources, shader->local_resource_count))
        return false;

    if (!VerifyResources(shader, shader->global_resources, shader->global_resource_count))
        return false;

    shaderc_compiler_t compiler = shaderc_compiler_initialize();
    shaderc_compilation_result_t result;
    shaderc_compile_options_t shaderc_compile_opts;

    // The block of material properties, and where the material system puts each of them
    const shaderfx::UniformBufferDefinition* properties = nullptr;
    for (u32 i = 0; i < shader->local_resource_count; i++) {
        for (u32 j = 0; j < shader->local_resources[i].binding_count; j++) {
            const shaderfx::ResourceBinding& binding = shader->local_resources[i].bindings[j];
            if (binding.set != 0) {
                continue;
            }

            if (binding.type == r::ResourceType::StorageBuffer) {
                properties = &shader->storage_buffers[binding.parent_index];
            } else if (binding.type == r::ResourceType::UniformBuffer) {
                properties = &shader->uniform_buffers[binding.parent_index];
            }
        }
    }

    u32 property_count = properties ? properties->field_count : 0;
    u32 properties_end = 0;
    u32* property_offsets = ArenaPushArray(arena, u32, property_count);
    for (u32 i = 0; i < property_count; i++) {
        property_offsets[i] = (u32)math::AlignUp(properties_end, r::ShaderDataType::GetAlignment(properties->fields[i].type));
        properties_end = property_offsets[i] + (u32)r::ShaderDataType::SizeOf(properties->fields[i].type);
    }

    kraft::Buffer binary_output;
    binary_output.Writeu32(KRAFT_SHADERFX_FORMAT);
    binary_output.WriteString(shader->name);
    // Only the source's name, so the output is the same wherever the compiler is run from
    binary_output.WriteString(fs::Basename(arena, shader->resource_path));

    binary_output.Writeu32(shader->vertex_layout_count);
    for (u32 i = 0; i < shader->vertex_layout_count; i++) {
        binary_output.WriteString(shader->vertex_layouts[i].name);

        binary_output.Writeu32(shader->vertex_layouts[i].attribute_count);
        for (u32 j = 0; j < shader->vertex_layouts[i].attribute_count; j++) {
            binary_output.Writeu16(shader->vertex_layouts[i].attributes[j].location);
            binary_output.Writeu16(shader->vertex_layouts[i].attributes[j].binding);
            binary_output.Writeu16(shader->vertex_layouts[i].attributes[j].offset);
            // binary_output.WriteRaw(&shader->vertex_layouts[i].attributes[j].format, sizeof(r::ShaderDataType));
            binary_output.Writeu8(shader->vertex_layouts[i].attributes[j].format.UnderlyingType);
            binary_output.Writeu16(shader->vertex_layouts[i].attributes[j].format.ArraySize);
        }

        binary_output.Writeu32(shader->vertex_layouts[i].input_binding_count);
        for (u32 j = 0; j < shader->vertex_layouts[i].input_binding_count; j++) {
            binary_output.Writeu16(shader->vertex_layouts[i].input_bindings[j].binding);
            binary_output.Writeu16(shader->vertex_layouts[i].input_bindings[j].stride);
            binary_output.Writei32(shader->vertex_layouts[i].input_bindings[j].input_rate);
        }
    }

    binary_output.Writeu32(shader->local_resource_count);
    for (u32 i = 0; i < shader->local_resource_count; i++) {
        binary_output.WriteString(shader->local_resources[i].name);
        binary_output.Writeu32(shader->local_resources[i].binding_count);
        for (u32 j = 0; j < shader->local_resources[i].binding_count; j++) {
            binary_output.WriteString(shader->local_resources[i].bindings[j].name);
            binary_output.Writeu16(shader->local_resources[i].bindings[j].set);
            binary_output.Writeu16(shader->local_resources[i].bindings[j].binding);
            binary_output.Writeu16(shader->local_resources[i].bindings[j].size);
            binary_output.Writei16(shader->local_resources[i].bindings[j].parent_index);
            binary_output.Writei32(shader->local_resources[i].bindings[j].type);
            binary_output.Writei32(shader->local_resources[i].bindings[j].stage);
        }
    }

    binary_output.Writeu32(shader->global_resource_count);
    for (u32 i = 0; i < shader->global_resource_count; i++) {
        binary_output.WriteString(shader->global_resources[i].name);
        binary_output.Writeu32(shader->global_resources[i].binding_count);
        for (u32 j = 0; j < shader->global_resources[i].binding_count; j++) {
            binary_output.WriteString(shader->global_resources[i].bindings[j].name);
            binary_output.Writeu16(shader->global_resources[i].bindings[j].set);
            binary_output.Writeu16(shader->global_resources[i].bindings[j].binding);
            binary_output.Writeu16(shader->global_resources[i].bindings[j].size);
            binary_output.Writei16(shader->global_resources[i].bindings[j].parent_index);
            binary_output.Writei32(shader->global_resources[i].bindings[j].type);
            binary_output.Writei32(shader->global_resources[i].bindings[j].stage);
        }
    }

    binary_output.Writeu32(shader->constant_buffer_count);
    for (u32 i = 0; i < shader->constant_buffer_count; i++) {
        binary_output.WriteString(shader->constant_buffers[i].name);
        binary_output.Writeu32(shader->constant_buffers[i].field_count);
        for (u32 j = 0; j < shader->constant_buffers[i].field_count; j++) {
            binary_output.WriteString(shader->constant_buffers[i].fields[j].name);
            binary_output.Writei32(shader->constant_buffers[i].fields[j].stage);
            binary_output.WriteRaw(&shader->constant_buffers[i].fields[j].type, sizeof(r::ShaderDataType));
        }
    }

    binary_output.Writeu32(shader->uniform_buffer_count);
    for (u32 i = 0; i < shader->uniform_buffer_count; i++) {
        binary_output.WriteString(shader->uniform_buffers[i].name);
        binary_output.Writeu32(shader->uniform_buffers[i].field_count);
        for (u32 j = 0; j < shader->uniform_buffers[i].field_count; j++) {
            binary_output.WriteString(shader->uniform_buffers[i].fields[j].name);
            binary_output.WriteRaw(&shader->uniform_buffers[i].fields[j].type, sizeof(r::ShaderDataType));
        }
    }

    binary_output.Writeu32(shader->storage_buffer_count);
    for (u32 i = 0; i < shader->storage_buffer_count; i++) {
        binary_output.WriteString(shader->storage_buffers[i].name);
        binary_output.Writeu32(shader->storage_buffers[i].field_count);
        for (u32 j = 0; j < shader->storage_buffers[i].field_count; j++) {
            binary_output.WriteString(shader->storage_buffers[i].fields[j].name);
            binary_output.WriteRaw(&shader->storage_buffers[i].fields[j].type, sizeof(r::ShaderDataType));
        }
    }

    // RenderStates
    binary_output.Writeu32(shader->render_state_count);
    for (u32 i = 0; i < shader->render_state_count; i++) {
        binary_output.WriteString(shader->render_states[i].name);
        binary_output.Writei32(shader->render_states[i].cull_mode);
        binary_output.Writei32(shader->render_states[i].z_test_op);
        binary_output.Writebool(shader->render_states[i].z_write_enable);
        binary_output.Writebool(shader->render_states[i].blend_enable);
        binary_output.WriteRaw(&shader->render_states[i].blend_mode, sizeof(r::BlendState));
        binary_output.Writei32(shader->render_states[i].polygon_mode);
        binary_output.Writef32(shader->render_states[i].line_width);
    }

    // Variants
    binary_output.Writeu32(shader->variant_count);
    for (u32 v = 0; v < shader->variant_count; v++) {
        const shaderfx::VariantDefinition& variant = shader->variants[v];
        binary_output.WriteString(variant.name);

        // Write offsets into shared arrays
        binary_output.Writei64((i64)(variant.vertex_layout - &shader->vertex_layouts[0]));
        binary_output.Writei64((i64)(shader->local_resource_count > 0 && variant.resources ? variant.resources - &shader->local_resources[0] : -1));
        binary_output.Writei64((i64)(variant.contant_buffers - &shader->constant_buffers[0]));
        binary_output.Writei64((i64)(variant.render_state - &shader->render_states[0]));

        // Output flags
        binary_output.Writebool(variant.has_color_output);
        binary_output.Writebool(variant.has_depth_output);
        binary_output.Writeu8(variant.msaa_samples);

        // Compile and write shader stages for this variant
        binary_output.Writeu32(variant.shader_stage_count);
        for (u32 j = 0; j < variant.shader_stage_count; j++) {
            const shaderfx::VariantDefinition::ShaderDefinition& shader_def = variant.shader_stages[j];
            if (compiler_opts.verbose) {
                KDEBUG("Compiling variant '%S' shaderstage %d for '%S'", variant.name, shader_def.stage, shader->resource_path);
            }

            shaderc_compile_opts = shaderc_compile_options_initialize();
            ShaderIncludeUserData user_data = {
                .arena = arena,
                .shader = shader,
            };
            shaderc_compile_options_set_include_callbacks(shaderc_compile_opts, ShaderIncludeResolverFunction, ShaderIncludeResultReleaseFunction, &user_data);

            shaderc_shader_kind shader_kind;
            switch (shader_def.stage) {
            case r::ShaderStageFlags::SHADER_STAGE_FLAGS_VERTEX: {
                shader_kind = shaderc_vertex_shader;
                shaderc_compile_options_add_macro_definition(
                    shaderc_compile_opts, KRAFT_VERTEX_DEFINE, sizeof(KRAFT_VERTEX_DEFINE) - 1, KRAFT_SHADERFX_ENABLE_VAL, sizeof(KRAFT_SHADERFX_ENABLE_VAL) - 1
                );
            } break;

            case r::ShaderStageFlags::SHADER_STAGE_FLAGS_GEOMETRY: {
                shader_kind = shaderc_geometry_shader;
                shaderc_compile_options_add_macro_definition(
                    shaderc_compile_opts, KRAFT_GEOMETRY_DEFINE, sizeof(KRAFT_GEOMETRY_DEFINE) - 1, KRAFT_SHADERFX_ENABLE_VAL, sizeof(KRAFT_SHADERFX_ENABLE_VAL) - 1
                );
            } break;

            case r::ShaderStageFlags::SHADER_STAGE_FLAGS_FRAGMENT: {
                shader_kind = shaderc_fragment_shader;
                shaderc_compile_options_add_macro_definition(
                    shaderc_compile_opts, KRAFT_FRAGMENT_DEFINE, sizeof(KRAFT_FRAGMENT_DEFINE) - 1, KRAFT_SHADERFX_ENABLE_VAL, sizeof(KRAFT_SHADERFX_ENABLE_VAL) - 1
                );
            } break;

            case r::ShaderStageFlags::SHADER_STAGE_FLAGS_COMPUTE: {
                shader_kind = shaderc_compute_shader;
                shaderc_compile_options_add_macro_definition(
                    shaderc_compile_opts, KRAFT_COMPUTE_DEFINE, sizeof(KRAFT_COMPUTE_DEFINE) - 1, KRAFT_SHADERFX_ENABLE_VAL, sizeof(KRAFT_SHADERFX_ENABLE_VAL) - 1
                );
            } break;
            }

            result = shaderc_compile_into_spv(compiler, (char*)shader_def.code_fragment.code.ptr, shader_def.code_fragment.code.count, shader_kind, "shader", "main", shaderc_compile_opts);
            if (shaderc_result_get_compilation_status(result) == shaderc_compilation_status_success) {
                String8 spirv_binary = String8FromPtrAndLength((u8*)shaderc_result_get_bytes(result), shaderc_result_get_length(result));
                binary_output.Writei32(shader_def.stage);
                binary_output.WriteString(shader_def.code_fragment.name);
                binary_output.WriteString(spirv_binary);

                SpvReflectShaderModule module;
                SpvReflectResult spv_reflect_result = spvReflectCreateShaderModule((size_t)shaderc_result_get_length(result), (const void*)shaderc_result_get_bytes(result), &module);
                KASSERT(spv_reflect_result == SPV_REFLECT_RESULT_SUCCESS);

                // The GLSL struct has to have the same properties in the same places
                const SpvReflectDescriptorBinding* materials = spvReflectGetDescriptorBinding(&module, KRAFT_RENDERER_MATERIALS_BINDING, 0, &spv_reflect_result);
                if (materials) {
                    // The buffer's only member is the array of materials
                    const SpvReflectBlockVariable& material = materials->block.members[0];
                    const char* struct_name = material.type_description->type_name;
                    // spirv-reflect only fills in the variable's own copy for arrays with a fixed length
                    u32 struct_size = material.type_description->traits.array.stride;
                    for (u32 k = 0; k < property_count; k++) {
                        String8 name = properties->fields[k].name;
                        u32 size = (u32)r::ShaderDataType::SizeOf(properties->fields[k].type);
                        if (k >= material.member_count) {
                            KERROR("'%S' shader compilation failed with error: '%S' is in %S, but not in the GLSL struct %s", shader->resource_path, name, properties->name, struct_name);
                            return false;
                        }

                        const SpvReflectBlockVariable& member = material.members[k];
                        if (!StringEqual(name, String8FromCString((char*)member.name)) || member.offset != property_offsets[k] || member.size != size) {
                            KERROR(
                                "'%S' shader compilation failed with error: %S has '%S' at byte %d (%d bytes), but the GLSL struct %s has '%s' at byte %d (%d bytes)",
                                shader->resource_path,
                                properties->name,
                                name,
                                property_offsets[k],
                                size,
                                struct_name,
                                member.name,
                                member.offset,
                                member.size
                            );
                            return false;
                        }
                    }

                    if (properties && material.member_count > property_count) {
                        KERROR(
                            "'%S' shader compilation failed with error: '%s' is in the GLSL struct %s, but not in %S", shader->resource_path, material.members[property_count].name, struct_name, properties->name
                        );
                        return false;
                    }

                    if (shader->material_size != 0 && shader->material_size != struct_size) {
                        KERROR(
                            "'%S' shader compilation failed with error: %s is %d bytes, but another variant's or stage's struct is %d", shader->resource_path, struct_name, struct_size, shader->material_size
                        );
                        return false;
                    }

                    shader->material_size = struct_size;
                }

                // Enumerate and extract shader's input variables
                u32 var_count = 0;
                SPIRV_REFLECT_CHECK(spvReflectEnumerateInputVariables(&module, &var_count, NULL));

                SpvReflectInterfaceVariable** input_vars = ArenaPushArray(arena, SpvReflectInterfaceVariable*, var_count);
                SPIRV_REFLECT_CHECK(spvReflectEnumerateInputVariables(&module, &var_count, input_vars));

                u32 descriptor_set_count = 0;
                SPIRV_REFLECT_CHECK(spvReflectEnumerateDescriptorSets(&module, &descriptor_set_count, NULL));

                SpvReflectDescriptorSet** descriptor_sets = ArenaPushArray(arena, SpvReflectDescriptorSet*, descriptor_set_count);
                SPIRV_REFLECT_CHECK(spvReflectEnumerateDescriptorSets(&module, &descriptor_set_count, descriptor_sets));

                for (u32 set_idx = 0; set_idx < descriptor_set_count; set_idx++) {
                    SpvReflectDescriptorSet* descriptor_set = descriptor_sets[set_idx];
                    printf("Set = %d Bindings = %d\n", descriptor_set->set, descriptor_set->binding_count);

                    for (u32 binding_idx = 0; binding_idx < descriptor_set->binding_count; binding_idx++) {
                        SpvReflectDescriptorBinding* binding = descriptor_set->bindings[binding_idx];
                        printf("\tBinding %d '%s' %d Type name: '%s'\n", binding->binding, binding->name, binding->descriptor_type, binding->type_description->type_name, binding->descriptor_type);
                    }
                }

                spvReflectDestroyShaderModule(&module);

                // Also write spirv file
                if (compiler_opts.write_spirv_for_shaders) {
                    fs::FileHandle file_handle;
                    String8 base_dir = fs::Dirname(arena, output_path);
                    String8 extension = (shader_kind == shaderc_vertex_shader ? String8Raw(".vert.spv") : String8Raw(".frag.spv"));

                    String8 spirv_output_path = fs::PathJoin(arena, base_dir, shader->name);
                    spirv_output_path = fs::PathJoin(arena, spirv_output_path, extension);

                    if (fs::OpenFile(spirv_output_path, fs::FILE_OPEN_MODE_WRITE, true, &file_handle)) {
                        fs::WriteFile(&file_handle, spirv_binary.ptr, spirv_binary.count);
                        fs::CloseFile(&file_handle);

                        KDEBUG("Wrote %S", spirv_output_path);
                    } else {
                        KERROR("[CompileKFX]: Failed to write spv output to file %S", output_path);
                        return false;
                    }
                }

                shaderc_result_release(result);
            } else {
                KERROR("%d shader compilation failed with error:\n%s", shader_def.stage, shaderc_result_get_error_message(result));

                shaderc_result_release(result);
                shaderc_compiler_release(compiler);

                return false;
            }
        }
    }

    shaderc_compiler_release(compiler);

    // The shader never reads its materials, but their properties still need room
    if (shader->material_size == 0) {
        shader->material_size = properties_end;
    }

    binary_output.Writeu32(shader->material_size);

    fs::FileHandle file;
    if (fs::OpenFile(output_path, fs::FILE_OPEN_MODE_WRITE, true, &file)) {
        fs::WriteFile(&file, (u8*)binary_output.Data(), binary_output.Length);
        fs::CloseFile(&file);
    } else {
        KERROR("[CompileKFX]: Failed to write binary output to file '%S'", output_path);
        return false;
    }

    return true;
}

using namespace kraft;

int Init() {
    auto& args = kraft::Engine::GetCommandLineArgs();
    if (args.count < 2) {
        KWARN("No command line arguments provided. At least one parameter is required.");
        return false;
    }

    ArenaAllocator* path_arena = CreateArena({.ChunkSize = KRAFT_SIZE_KB(4), .Alignment = 8});
    String8 base_path = fs::CleanPath(path_arena, args.ptr[1]);
    ShaderFxCompilerOpts compiler_opts;
    for (int i = 0; i < args.count; i++) {
        if (StringEqual(args.ptr[i], String8Raw("--verbose"))) {
            compiler_opts.verbose = true;
        } else if (StringEqual(args.ptr[i], String8Raw("--write-spv"))) {
            compiler_opts.write_spirv_for_shaders = true;
        }
    }

    int failed_tasks = 0;
    ArenaAllocator* arena = CreateArena({.ChunkSize = KRAFT_SIZE_MB(16), .Alignment = 64});

    if (fs::FileExists(base_path)) {
        String8 output_filepath = StringCat(arena, base_path, String8Raw(".bkfx"));
        bool result = CompileShaderFX(arena, base_path, output_filepath, compiler_opts);
        if (true == result) {
            KSUCCESS("Compiled %S to %S", base_path, output_filepath);
        } else {
            KERROR("Failed to compile %S", base_path);
            failed_tasks++;
        }
    } else {
        fs::Directory directory = fs::ReadDir(arena, base_path);
        for (int i = 0; i < directory.entry_count; i++) {
            if (StringEndsWith(directory.entries[i].name, String8Raw(".kfx"))) {
                String8 shaderfx_filepath = fs::PathJoin(arena, base_path, directory.entries[i].name);
                String8 output_filepath = StringCat(arena, shaderfx_filepath, String8Raw(".bkfx"));
                bool result = CompileShaderFX(arena, shaderfx_filepath, output_filepath, compiler_opts);
                if (true == result) {
                    KSUCCESS("Compiled %S to %S", shaderfx_filepath, output_filepath);
                } else {
                    KERROR("Failed to compile %S", shaderfx_filepath);
                    failed_tasks++;
                }
            }
        }
    }

    DestroyArena(arena);
    return failed_tasks;
}

int main(int argc, char** argv) {
    ThreadContext* thread_context = CreateThreadContext();
    SetCurrentThreadContext(thread_context);

    kraft::EngineConfig config = {
        .argc = argc,
        .argv = argv,
        .application_name = S("KraftShaderCompiler"),
        .console_app = true,
    };

    kraft::CreateEngine(&config);

    int error_count = Init();

    kraft::DestroyEngine();

    return error_count;
}
