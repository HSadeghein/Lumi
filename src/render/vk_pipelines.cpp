// Shader modules (checked against the bindless heap through their SPIR-V
// reflection) and graphics and compute pipelines, all on the heap's one
// pipeline layout.

#include <algorithm>
#include <string>

#include <SDL3/SDL.h>

#include "render/vk_internal.hpp"

namespace lumi {

namespace {

// The descriptor kind and image dimension each heap binding holds.
struct heap_binding {
    spirv_resource_kind kind;
    uint32_t            dimensions;  // images only
};
constexpr heap_binding HEAP_BINDINGS[BINDLESS_BINDING_COUNT] = {
    {spirv_resource_kind::sampled_image, 2},   // BINDLESS_TEXTURES_2D
    {spirv_resource_kind::sampled_image, 3},   // BINDLESS_TEXTURES_3D
    {spirv_resource_kind::sampler, 0},         // BINDLESS_SAMPLERS
    {spirv_resource_kind::storage_image, 2},   // BINDLESS_STORAGE_TEXTURES_2D
    {spirv_resource_kind::storage_image, 3},   // BINDLESS_STORAGE_TEXTURES_3D
    {spirv_resource_kind::storage_buffer, 0},  // BINDLESS_BUFFERS
};

// Whether every resource the shader declares is a view of the heap, as the
// LUMI_* macros declare them. Anything else - a stray register(), a
// ConstantBuffer - has no descriptor behind it, so it is refused here with
// its location rather than left to fail on the GPU.
bool uses_only_heap(const vk_shader& shader)
{
    const spirv_reflection& r = shader.reflection;
    for (uint32_t i = 0; i < r.binding_count; ++i) {
        const spirv_binding& b = r.bindings[i];
        const bool           known =
            b.set == 0 && b.binding < BINDLESS_BINDING_COUNT &&
            HEAP_BINDINGS[b.binding].kind == b.kind &&
            (HEAP_BINDINGS[b.binding].dimensions == 0 ||
             HEAP_BINDINGS[b.binding].dimensions == b.dimensions);
        if (!known) {
            SDL_LogError(SDL_LOG_CATEGORY_GPU,
                         "%s: declares a resource at set %u, binding %u that "
                         "is not part of the bindless heap; declare resources "
                         "with the LUMI_* macros (shared/shader_shared.h)",
                         shader.name.c_str(), b.set, b.binding);
            return false;
        }
    }
    return true;
}

}  // namespace

std::unique_ptr<vk_shader> make_vk_shader(gpu_device&                  d,
                                          const std::vector<uint32_t>& spirv,
                                          gpu_shader_stage             stage,
                                          const char* entry_point,
                                          const char* name)
{
    auto shader         = std::make_unique<vk_shader>();
    shader->stage       = stage;
    shader->entry_point = entry_point;
    shader->name        = name;
    if (!reflect_spirv(spirv.data(), spirv.size(), shader->reflection)) {
        SDL_LogError(SDL_LOG_CATEGORY_GPU,
                     "%s: could not reflect the compiled SPIR-V", name);
        return nullptr;
    }
    if (!uses_only_heap(*shader))
        return nullptr;
    if (!vk_take(d.device.createShaderModule({
                     .codeSize = spirv.size() * sizeof(uint32_t),
                     .pCode    = spirv.data(),
                 }),
                 shader->module, "vkCreateShaderModule"))
        return nullptr;
    set_debug_name(d, VK_OBJECT_TYPE_SHADER_MODULE,
                   reinterpret_cast<uint64_t>(
                       static_cast<VkShaderModule>(*shader->module)),
                   name);
    return shader;
}

// ---- vulkan_backend ------------------------------------------------------------

vk_shader* vulkan_backend::compile_shader(const char*      file_name,
                                          const char*      entry_point,
                                          gpu_shader_stage stage)
{
    gpu_device&           d = *m_device;
    std::vector<uint32_t> spirv;
    bool                  from_cache = false;
    if (!compile_hlsl_to_spirv(*d.compiler, file_name, entry_point, stage,
                               spirv, from_cache))
        return nullptr;
    ++(from_cache ? d.shaders_cached : d.shaders_compiled);
    const std::string name = std::string(file_name) + " (" + entry_point + ")";
    return make_vk_shader(d, spirv, stage, entry_point, name.c_str()).release();
}

vk_compute_pipeline* vulkan_backend::compile_compute_pipeline(
    const char* file_name, const char* entry_point)
{
    gpu_device&                d = *m_device;
    std::unique_ptr<vk_shader> shader(
        compile_shader(file_name, entry_point, gpu_shader_stage::compute));
    if (!shader)
        return nullptr;
    auto pipeline  = std::make_unique<vk_compute_pipeline>();
    pipeline->name = file_name;
    if (!vk_take(d.device.createComputePipeline(
                     d.pipeline_cache,
                     {
                         .stage  = {.stage  = vk::ShaderStageFlagBits::eCompute,
                                    .module = *shader->module,
                                    .pName  = shader->entry_point.c_str()},
                         .layout = *d.heap.pipeline_layout,
                     }),
                 pipeline->pipeline, "vkCreateComputePipelines"))
        return nullptr;
    set_debug_name(d, VK_OBJECT_TYPE_PIPELINE,
                   reinterpret_cast<uint64_t>(
                       static_cast<VkPipeline>(*pipeline->pipeline)),
                   file_name);
    return pipeline.release();
}

vk_graphics_pipeline* vulkan_backend::create_graphics_pipeline(
    const gpu_graphics_pipeline_desc& desc)
{
    gpu_device& d = *m_device;
    if (!desc.vertex_shader || !desc.fragment_shader)
        return nullptr;
    const vk::PipelineShaderStageCreateInfo stage_info[] = {
        {.stage  = vk::ShaderStageFlagBits::eVertex,
         .module = *desc.vertex_shader->module,
         .pName  = desc.vertex_shader->entry_point.c_str()},
        {.stage  = vk::ShaderStageFlagBits::eFragment,
         .module = *desc.fragment_shader->module,
         .pName  = desc.fragment_shader->entry_point.c_str()},
    };

    vk::VertexInputBindingDescription   bindings[8]{};
    vk::VertexInputAttributeDescription attributes[16]{};
    const uint32_t binding_count   = std::min(desc.vertex_buffer_count, 8u);
    const uint32_t attribute_count = std::min(desc.vertex_attribute_count, 16u);
    for (uint32_t i = 0; i < binding_count; ++i)
        bindings[i] = {
            desc.vertex_buffers[i].slot, desc.vertex_buffers[i].pitch,
            desc.vertex_buffers[i].per_instance ? vk::VertexInputRate::eInstance
                                                : vk::VertexInputRate::eVertex};
    for (uint32_t i = 0; i < attribute_count; ++i)
        attributes[i] = {desc.vertex_attributes[i].location,
                         desc.vertex_attributes[i].buffer_slot,
                         vk::Format(desc.vertex_attributes[i].format),
                         desc.vertex_attributes[i].offset};
    const vk::PipelineVertexInputStateCreateInfo vertex_input{
        .vertexBindingDescriptionCount   = binding_count,
        .pVertexBindingDescriptions      = bindings,
        .vertexAttributeDescriptionCount = attribute_count,
        .pVertexAttributeDescriptions    = attributes,
    };
    const vk::PipelineInputAssemblyStateCreateInfo input_assembly{
        .topology = vk::PrimitiveTopology(desc.topology),
    };
    const vk::PipelineViewportStateCreateInfo viewport{
        .viewportCount = 1,
        .scissorCount  = 1,
    };
    const vk::PipelineRasterizationStateCreateInfo raster{
        .depthClampEnable        = desc.enable_depth_clip ? VK_FALSE : VK_TRUE,
        .polygonMode             = vk::PolygonMode::eFill,
        .cullMode                = vk::CullModeFlags(desc.cull_mode),
        .frontFace               = vk::FrontFace(desc.front_face),
        .depthBiasEnable         = desc.enable_depth_bias ? VK_TRUE : VK_FALSE,
        .depthBiasConstantFactor = desc.depth_bias_constant_factor,
        .depthBiasSlopeFactor    = desc.depth_bias_slope_factor,
        .lineWidth               = 1.0f,
    };
    const vk::PipelineMultisampleStateCreateInfo multisample{
        .rasterizationSamples = vk::SampleCountFlagBits::e1,
    };
    const vk::PipelineDepthStencilStateCreateInfo depth{
        .depthTestEnable  = desc.enable_depth_test ? VK_TRUE : VK_FALSE,
        .depthWriteEnable = desc.enable_depth_write ? VK_TRUE : VK_FALSE,
        .depthCompareOp   = vk::CompareOp(desc.compare_op),
    };

    vk::PipelineColorBlendAttachmentState blends[GPU_MAX_COLOR_TARGETS]{};
    vk::Format                            formats[GPU_MAX_COLOR_TARGETS]{};
    const uint32_t                        color_count =
        std::min(desc.color_target_count, GPU_MAX_COLOR_TARGETS);
    for (uint32_t i = 0; i < color_count; ++i) {
        const gpu_blend_state& b = desc.color_targets[i].blend;
        formats[i]               = vk::Format(desc.color_targets[i].format);
        blends[i]                = {
            .blendEnable         = b.enable_blend ? VK_TRUE : VK_FALSE,
            .srcColorBlendFactor = vk::BlendFactor(b.src_color_blendfactor),
            .dstColorBlendFactor = vk::BlendFactor(b.dst_color_blendfactor),
            .colorBlendOp        = vk::BlendOp(b.color_blend_op),
            .srcAlphaBlendFactor = vk::BlendFactor(b.src_alpha_blendfactor),
            .dstAlphaBlendFactor = vk::BlendFactor(b.dst_alpha_blendfactor),
            .alphaBlendOp        = vk::BlendOp(b.alpha_blend_op),
            .colorWriteMask      = vk::ColorComponentFlagBits::eR |
                                   vk::ColorComponentFlagBits::eG |
                                   vk::ColorComponentFlagBits::eB |
                                   vk::ColorComponentFlagBits::eA,
        };
    }
    const vk::PipelineColorBlendStateCreateInfo blend{
        .attachmentCount = color_count,
        .pAttachments    = blends,
    };
    const vk::DynamicState dynamic_states[] = {vk::DynamicState::eViewport,
                                               vk::DynamicState::eScissor};
    const vk::PipelineDynamicStateCreateInfo dynamic{
        .dynamicStateCount = 2,
        .pDynamicStates    = dynamic_states,
    };
    const vk::PipelineRenderingCreateInfo rendering{
        .colorAttachmentCount    = color_count,
        .pColorAttachmentFormats = formats,
        .depthAttachmentFormat   = vk::Format(desc.depth_format),
    };

    auto pipeline  = std::make_unique<vk_graphics_pipeline>();
    pipeline->name = desc.name ? desc.name : "graphics";
    if (!vk_take(d.device.createGraphicsPipeline(
                     d.pipeline_cache,
                     {
                         .pNext               = &rendering,
                         .stageCount          = 2,
                         .pStages             = stage_info,
                         .pVertexInputState   = &vertex_input,
                         .pInputAssemblyState = &input_assembly,
                         .pViewportState      = &viewport,
                         .pRasterizationState = &raster,
                         .pMultisampleState   = &multisample,
                         .pDepthStencilState  = &depth,
                         .pColorBlendState    = &blend,
                         .pDynamicState       = &dynamic,
                         .layout              = *d.heap.pipeline_layout,
                     }),
                 pipeline->pipeline, "vkCreateGraphicsPipelines"))
        return nullptr;
    set_debug_name(d, VK_OBJECT_TYPE_PIPELINE,
                   reinterpret_cast<uint64_t>(
                       static_cast<VkPipeline>(*pipeline->pipeline)),
                   pipeline->name.c_str());
    return pipeline.release();
}

}  // namespace lumi
