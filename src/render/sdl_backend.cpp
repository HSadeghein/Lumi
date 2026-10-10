#include "render/sdl_backend.hpp"

#include "platform/platform.hpp"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <utility>

namespace lumi {

namespace {
// SDL's Windows log output writes every message twice: once to the debugger via
// OutputDebugString and once to stderr. A host that shows both streams - VS
// Code's Debug Console under cppvsdbg does - then displays each line
// duplicated. Emitting it once ourselves is the fix; stderr is the stream that
// reaches the Debug Console and a terminal alike.
void SDLCALL log_message_once(void* /*userdata*/, int /*category*/,
                              SDL_LogPriority /*priority*/, const char* message)
{
    std::fprintf(stderr, "%s\n", message);
    // Flushed per message so the log stays in step with anything else writing
    // to stderr, and survives a crash mid-frame.
    std::fflush(stderr);
}
}  // namespace

std::optional<sdl_backend> sdl_backend::create(const window_config& config)
{
    // Before SDL_Init, so a failure below is reported through it too.
    SDL_SetLogOutputFunction(log_message_once, nullptr);

    // Filled in step by step; returning early destroys it, which releases
    // exactly the steps that succeeded.
    sdl_backend backend;

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        SDL_Log("SDL_Init failed: %s", SDL_GetError());
        return std::nullopt;
    }
    backend.m_owns_sdl = true;

    backend.m_window = SDL_CreateWindow(
        config.title.c_str(), static_cast<int>(config.width),
        static_cast<int>(config.height), config.hidden ? SDL_WINDOW_HIDDEN : 0);
    if (!backend.m_window) {
        SDL_Log("SDL_CreateWindow failed: %s", SDL_GetError());
        return std::nullopt;
    }

    const SDL_GPUShaderFormat shader_format =
        SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL;
    constexpr bool use_debug_mode = false;
    backend.m_device =
        SDL_CreateGPUDevice(shader_format, use_debug_mode, nullptr);
    if (!backend.m_device) {
        SDL_Log("SDL_CreateGPUDevice failed: %s", SDL_GetError());
        return std::nullopt;
    }

    if (!SDL_ClaimWindowForGPUDevice(backend.m_device, backend.m_window)) {
        SDL_Log("SDL_ClaimWindowForGPUDevice failed: %s", SDL_GetError());
        return std::nullopt;
    }

    if (!SDL_ShaderCross_Init()) {
        SDL_Log("SDL_ShaderCross_Init failed: %s", SDL_GetError());
        return std::nullopt;
    }
    backend.m_owns_shadercross = true;

    return backend;
}

sdl_backend::sdl_backend(sdl_backend&& other) noexcept
    : m_owns_sdl(std::exchange(other.m_owns_sdl, false)),
      m_owns_shadercross(std::exchange(other.m_owns_shadercross, false)),
      m_window(std::exchange(other.m_window, nullptr)),
      m_device(std::exchange(other.m_device, nullptr))
{}

sdl_backend& sdl_backend::operator=(sdl_backend&& other) noexcept
{
    if (this != &other) {
        release();
        m_owns_sdl         = std::exchange(other.m_owns_sdl, false);
        m_owns_shadercross = std::exchange(other.m_owns_shadercross, false);
        m_window           = std::exchange(other.m_window, nullptr);
        m_device           = std::exchange(other.m_device, nullptr);
    }
    return *this;
}

sdl_backend::~sdl_backend()
{
    release();
}

void sdl_backend::release()
{
    if (m_owns_shadercross)
        SDL_ShaderCross_Quit();

    if (m_device) {
        // Harmless if the claim never happened: SDL ignores an unclaimed
        // window here.
        if (m_window)
            SDL_ReleaseWindowFromGPUDevice(m_device, m_window);
        SDL_DestroyGPUDevice(m_device);
    }
    if (m_window)
        SDL_DestroyWindow(m_window);
    if (m_owns_sdl)
        SDL_Quit();

    m_owns_sdl         = false;
    m_owns_shadercross = false;
    m_window           = nullptr;
    m_device           = nullptr;
}

const char* sdl_backend::get_device_driver() const
{
    return SDL_GetGPUDeviceDriver(m_device);
}

SDL_GPUShader* sdl_backend::compile_graphics_shader_hlsl(
    std::string const& source, std::string const& entry_point,
    SDL_ShaderCross_ShaderStage stage, uint32_t num_uniform_buffers,
    uint32_t num_storage_buffers, uint32_t num_samplers,
    std::string const& include_dir, std::string const& debug_name)
{
    // The name DXC reports in diagnostics is whatever this property holds; with
    // no property set, shadercross passes DXC no input file name and DXC falls
    // back to the placeholder "hlsl.hlsl". It also names the GPU shader object,
    // which is what a capture tool shows.
    SDL_PropertiesID props = 0;
    if (!debug_name.empty()) {
        props = SDL_CreateProperties();
        SDL_SetStringProperty(props,
                              SDL_SHADERCROSS_PROP_SHADER_DEBUG_NAME_STRING,
                              debug_name.c_str());
    }

    SDL_ShaderCross_HLSL_Info hlsl_info{};
    hlsl_info.source      = source.c_str();
    hlsl_info.entrypoint  = entry_point.c_str();
    hlsl_info.include_dir = include_dir.empty() ? nullptr : include_dir.c_str();
    hlsl_info.defines     = nullptr;
    hlsl_info.shader_stage = stage;
    hlsl_info.props        = props;

    size_t spirv_size = 0;
    void* spirv = SDL_ShaderCross_CompileSPIRVFromHLSL(&hlsl_info, &spirv_size);
    if (!spirv) {
        SDL_Log("SDL_ShaderCross_CompileSPIRVFromHLSL failed: %s",
                SDL_GetError());
        if (props)
            SDL_DestroyProperties(props);
        return nullptr;
    }

    SDL_ShaderCross_SPIRV_Info spirv_info{};
    spirv_info.bytecode      = static_cast<const Uint8*>(spirv);
    spirv_info.bytecode_size = spirv_size;
    spirv_info.entrypoint    = entry_point.c_str();
    spirv_info.shader_stage  = stage;
    spirv_info.props         = props;

    SDL_ShaderCross_GraphicsShaderResourceInfo resource_info{};
    resource_info.num_uniform_buffers = num_uniform_buffers;
    resource_info.num_storage_buffers = num_storage_buffers;
    resource_info.num_samplers        = num_samplers;

    SDL_GPUShader* shader = SDL_ShaderCross_CompileGraphicsShaderFromSPIRV(
        m_device, &spirv_info, &resource_info, 0);
    SDL_free(spirv);
    if (props)
        SDL_DestroyProperties(props);

    if (!shader)
        SDL_Log("SDL_ShaderCross_CompileGraphicsShaderFromSPIRV failed: %s",
                SDL_GetError());

    return shader;
}

SDL_GPUShader* sdl_backend::compile_graphics_shader_hlsl_file(
    std::string const& file_name, std::string const& entry_point,
    SDL_ShaderCross_ShaderStage stage, uint32_t num_uniform_buffers,
    uint32_t num_storage_buffers, uint32_t num_samplers)
{
    const std::string path = get_shader_dir() + "/" + file_name;

    std::ifstream file(path);
    if (!file.is_open()) {
        SDL_Log("Failed to open shader '%s'", path.c_str());
        return nullptr;
    }

    std::ostringstream source;
    source << file.rdbuf();

    // Logged per file rather than per pipeline so a reload shows exactly which
    // shaders were recompiled, and a compile error is preceded by the name of
    // the file that produced it.
    SDL_Log("Compiling shader '%s' (%s)", file_name.c_str(),
            entry_point.c_str());

    // Passed as the debug name so a compiler error names this file rather than
    // DXC's placeholder. Deliberately the bare file name, not the full path:
    // DXC treats it as the source's own location when resolving quoted
    // #includes, and the shared headers are meant to come from include_dir.
    return compile_graphics_shader_hlsl(
        source.str(), entry_point, stage, num_uniform_buffers,
        num_storage_buffers, num_samplers, get_shader_include_dir(), file_name);
}

SDL_GPUComputePipeline* sdl_backend::compile_compute_pipeline_hlsl_file(
    std::string const& file_name, std::string const& entry_point)
{
    const std::string path = get_shader_dir() + "/" + file_name;

    std::ifstream file(path);
    if (!file.is_open()) {
        SDL_Log("Failed to open shader '%s'", path.c_str());
        return nullptr;
    }

    std::ostringstream source;
    source << file.rdbuf();

    SDL_Log("Compiling shader '%s' (%s)", file_name.c_str(),
            entry_point.c_str());

    const std::string include_dir = get_shader_include_dir();

    SDL_ShaderCross_HLSL_Info hlsl_info{};
    const std::string         source_str = source.str();
    hlsl_info.source                     = source_str.c_str();
    hlsl_info.entrypoint                 = entry_point.c_str();
    hlsl_info.include_dir = include_dir.empty() ? nullptr : include_dir.c_str();
    hlsl_info.defines     = nullptr;
    hlsl_info.shader_stage = SDL_SHADERCROSS_SHADERSTAGE_COMPUTE;

    size_t spirv_size = 0;
    void* spirv = SDL_ShaderCross_CompileSPIRVFromHLSL(&hlsl_info, &spirv_size);
    if (!spirv) {
        SDL_Log("SDL_ShaderCross_CompileSPIRVFromHLSL failed: %s",
                SDL_GetError());
        return nullptr;
    }

    SDL_ShaderCross_ComputePipelineMetadata* metadata =
        SDL_ShaderCross_ReflectComputeSPIRV(static_cast<const Uint8*>(spirv),
                                            spirv_size, 0);
    if (!metadata) {
        SDL_Log("SDL_ShaderCross_ReflectComputeSPIRV failed: %s",
                SDL_GetError());
        SDL_free(spirv);
        return nullptr;
    }

    SDL_ShaderCross_SPIRV_Info spirv_info{};
    spirv_info.bytecode      = static_cast<const Uint8*>(spirv);
    spirv_info.bytecode_size = spirv_size;
    spirv_info.entrypoint    = entry_point.c_str();
    spirv_info.shader_stage  = SDL_SHADERCROSS_SHADERSTAGE_COMPUTE;

    SDL_GPUComputePipeline* pipeline =
        SDL_ShaderCross_CompileComputePipelineFromSPIRV(m_device, &spirv_info,
                                                        metadata, 0);
    SDL_free(metadata);
    SDL_free(spirv);

    if (!pipeline)
        SDL_Log("SDL_ShaderCross_CompileComputePipelineFromSPIRV failed: %s",
                SDL_GetError());

    return pipeline;
}

SDL_GPUTextureFormat sdl_backend::get_swapchain_texture_format() const
{
    return SDL_GetGPUSwapchainTextureFormat(m_device, m_window);
}

SDL_GPUGraphicsPipeline* sdl_backend::create_graphics_pipeline(
    const SDL_GPUGraphicsPipelineCreateInfo& info)
{
    SDL_GPUGraphicsPipeline* pipeline =
        SDL_CreateGPUGraphicsPipeline(m_device, &info);
    if (!pipeline)
        SDL_Log("SDL_CreateGPUGraphicsPipeline failed: %s", SDL_GetError());
    return pipeline;
}

SDL_GPUBuffer* sdl_backend::create_buffer(const SDL_GPUBufferCreateInfo& info)
{
    return SDL_CreateGPUBuffer(m_device, &info);
}

SDL_GPUTransferBuffer* sdl_backend::create_transfer_buffer(
    const SDL_GPUTransferBufferCreateInfo& info)
{
    return SDL_CreateGPUTransferBuffer(m_device, &info);
}

void* sdl_backend::map_transfer_buffer(SDL_GPUTransferBuffer* buffer,
                                       bool                   cycle)
{
    return SDL_MapGPUTransferBuffer(m_device, buffer, cycle);
}

void sdl_backend::unmap_transfer_buffer(SDL_GPUTransferBuffer* buffer)
{
    SDL_UnmapGPUTransferBuffer(m_device, buffer);
}

SDL_GPUTexture* sdl_backend::create_texture(
    const SDL_GPUTextureCreateInfo& info)
{
    return SDL_CreateGPUTexture(m_device, &info);
}

bool sdl_backend::texture_supports_format(SDL_GPUTextureFormat     format,
                                          SDL_GPUTextureType       type,
                                          SDL_GPUTextureUsageFlags usage) const
{
    return SDL_GPUTextureSupportsFormat(m_device, format, type, usage);
}

SDL_GPUSampler* sdl_backend::create_sampler(
    const SDL_GPUSamplerCreateInfo& info)
{
    return SDL_CreateGPUSampler(m_device, &info);
}

SDL_GPUCommandBuffer* sdl_backend::acquire_command_buffer()
{
    SDL_GPUCommandBuffer* cmd_buf = SDL_AcquireGPUCommandBuffer(m_device);
    if (!cmd_buf)
        SDL_Log("SDL_AcquireGPUCommandBuffer failed: %s", SDL_GetError());
    return cmd_buf;
}

bool sdl_backend::submit_command_buffer(SDL_GPUCommandBuffer* cmd_buf)
{
    return SDL_SubmitGPUCommandBuffer(cmd_buf);
}

void sdl_backend::cancel_command_buffer(SDL_GPUCommandBuffer* cmd_buf)
{
    SDL_CancelGPUCommandBuffer(cmd_buf);
}

bool sdl_backend::wait_and_acquire_swapchain_texture(
    SDL_GPUCommandBuffer* cmd_buf, SDL_GPUTexture** texture, Uint32* width,
    Uint32* height)
{
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd_buf, m_window, texture,
                                               width, height)) {
        SDL_Log("SDL_WaitAndAcquireGPUSwapchainTexture failed: %s",
                SDL_GetError());
        return false;
    }
    return true;
}

void sdl_backend::get_window_size_in_pixels(int* width, int* height) const
{
    SDL_GetWindowSizeInPixels(m_window, width, height);
}

void sdl_backend::set_relative_mouse_mode(bool enabled)
{
    SDL_SetWindowRelativeMouseMode(m_window, enabled);
}

SDL_GPUCopyPass* sdl_backend::begin_copy_pass(SDL_GPUCommandBuffer* cmd_buf)
{
    return SDL_BeginGPUCopyPass(cmd_buf);
}

void sdl_backend::end_copy_pass(SDL_GPUCopyPass* pass)
{
    SDL_EndGPUCopyPass(pass);
}

void sdl_backend::upload_to_buffer(SDL_GPUCopyPass*                     pass,
                                   const SDL_GPUTransferBufferLocation& source,
                                   const SDL_GPUBufferRegion& destination,
                                   bool                       cycle)
{
    SDL_UploadToGPUBuffer(pass, &source, &destination, cycle);
}

SDL_GPURenderPass* sdl_backend::begin_render_pass(
    SDL_GPUCommandBuffer* cmd_buf, const SDL_GPUColorTargetInfo* color_targets,
    Uint32 num_color_targets, const SDL_GPUDepthStencilTargetInfo* depth_target)
{
    return SDL_BeginGPURenderPass(cmd_buf, color_targets, num_color_targets,
                                  depth_target);
}

void sdl_backend::end_render_pass(SDL_GPURenderPass* pass)
{
    SDL_EndGPURenderPass(pass);
}

void sdl_backend::set_viewport(SDL_GPURenderPass* pass, float x, float y,
                               float width, float height)
{
    const SDL_GPUViewport viewport{x, y, width, height, 0.0f, 1.0f};
    SDL_SetGPUViewport(pass, &viewport);
}

void sdl_backend::set_scissor(SDL_GPURenderPass* pass, int x, int y, int width,
                              int height)
{
    const SDL_Rect rect{x, y, width, height};
    SDL_SetGPUScissor(pass, &rect);
}

void sdl_backend::bind_graphics_pipeline(SDL_GPURenderPass*       pass,
                                         SDL_GPUGraphicsPipeline* pipeline)
{
    SDL_BindGPUGraphicsPipeline(pass, pipeline);
}

void sdl_backend::bind_vertex_buffers(SDL_GPURenderPass*          pass,
                                      Uint32                      first_slot,
                                      const SDL_GPUBufferBinding* bindings,
                                      Uint32                      num_bindings)
{
    SDL_BindGPUVertexBuffers(pass, first_slot, bindings, num_bindings);
}

void sdl_backend::bind_index_buffer(SDL_GPURenderPass*          pass,
                                    const SDL_GPUBufferBinding& binding,
                                    SDL_GPUIndexElementSize     element_size)
{
    SDL_BindGPUIndexBuffer(pass, &binding, element_size);
}

void sdl_backend::bind_vertex_storage_buffers(SDL_GPURenderPass*    pass,
                                              Uint32                first_slot,
                                              SDL_GPUBuffer* const* buffers,
                                              Uint32                num_buffers)
{
    SDL_BindGPUVertexStorageBuffers(pass, first_slot, buffers, num_buffers);
}

void sdl_backend::bind_fragment_storage_buffers(SDL_GPURenderPass* pass,
                                                Uint32             first_slot,
                                                SDL_GPUBuffer* const* buffers,
                                                Uint32 num_buffers)
{
    SDL_BindGPUFragmentStorageBuffers(pass, first_slot, buffers, num_buffers);
}

void sdl_backend::bind_fragment_samplers(
    SDL_GPURenderPass* pass, Uint32 first_slot,
    const SDL_GPUTextureSamplerBinding* bindings, Uint32 num_bindings)
{
    SDL_BindGPUFragmentSamplers(pass, first_slot, bindings, num_bindings);
}

void sdl_backend::draw_indexed_primitives(
    SDL_GPURenderPass* pass, Uint32 num_indices, Uint32 num_instances,
    Uint32 first_index, Sint32 vertex_offset, Uint32 first_instance)
{
    SDL_DrawGPUIndexedPrimitives(pass, num_indices, num_instances, first_index,
                                 vertex_offset, first_instance);
}

void sdl_backend::draw_indexed_primitives_indirect(SDL_GPURenderPass* pass,
                                                   SDL_GPUBuffer*     buffer,
                                                   Uint32             offset,
                                                   Uint32 draw_count)
{
    SDL_DrawGPUIndexedPrimitivesIndirect(pass, buffer, offset, draw_count);
}

void sdl_backend::draw_primitives(SDL_GPURenderPass* pass, Uint32 num_vertices,
                                  Uint32 num_instances, Uint32 first_vertex,
                                  Uint32 first_instance)
{
    SDL_DrawGPUPrimitives(pass, num_vertices, num_instances, first_vertex,
                          first_instance);
}

void sdl_backend::draw_primitives_indirect(SDL_GPURenderPass* pass,
                                           SDL_GPUBuffer* buffer, Uint32 offset,
                                           Uint32 draw_count)
{
    SDL_DrawGPUPrimitivesIndirect(pass, buffer, offset, draw_count);
}

void sdl_backend::bind_vertex_samplers(
    SDL_GPURenderPass* pass, Uint32 first_slot,
    const SDL_GPUTextureSamplerBinding* bindings, Uint32 num_bindings)
{
    SDL_BindGPUVertexSamplers(pass, first_slot, bindings, num_bindings);
}

void sdl_backend::push_vertex_uniform_data(SDL_GPUCommandBuffer* cmd_buf,
                                           Uint32 slot, const void* data,
                                           Uint32 size)
{
    SDL_PushGPUVertexUniformData(cmd_buf, slot, data, size);
}

void sdl_backend::push_fragment_uniform_data(SDL_GPUCommandBuffer* cmd_buf,
                                             Uint32 slot, const void* data,
                                             Uint32 size)
{
    SDL_PushGPUFragmentUniformData(cmd_buf, slot, data, size);
}

SDL_GPUComputePass* sdl_backend::begin_compute_pass(
    SDL_GPUCommandBuffer*                        cmd_buf,
    const SDL_GPUStorageTextureReadWriteBinding* storage_textures,
    Uint32                                       num_storage_textures,
    const SDL_GPUStorageBufferReadWriteBinding*  storage_buffers,
    Uint32                                       num_storage_buffers)
{
    return SDL_BeginGPUComputePass(cmd_buf, storage_textures,
                                   num_storage_textures, storage_buffers,
                                   num_storage_buffers);
}

void sdl_backend::end_compute_pass(SDL_GPUComputePass* pass)
{
    SDL_EndGPUComputePass(pass);
}

void sdl_backend::bind_compute_pipeline(SDL_GPUComputePass*     pass,
                                        SDL_GPUComputePipeline* pipeline)
{
    SDL_BindGPUComputePipeline(pass, pipeline);
}

void sdl_backend::bind_compute_storage_buffers(SDL_GPUComputePass*   pass,
                                               Uint32                first_slot,
                                               SDL_GPUBuffer* const* buffers,
                                               Uint32 num_buffers)
{
    SDL_BindGPUComputeStorageBuffers(pass, first_slot, buffers, num_buffers);
}

void sdl_backend::dispatch_compute(SDL_GPUComputePass* pass,
                                   Uint32 groupcount_x, Uint32 groupcount_y,
                                   Uint32 groupcount_z)
{
    SDL_DispatchGPUCompute(pass, groupcount_x, groupcount_y, groupcount_z);
}

void sdl_backend::dispatch_compute_indirect(SDL_GPUComputePass* pass,
                                            SDL_GPUBuffer*      buffer,
                                            Uint32              offset)
{
    SDL_DispatchGPUComputeIndirect(pass, buffer, offset);
}

void sdl_backend::bind_compute_samplers(
    SDL_GPUComputePass* pass, Uint32 first_slot,
    const SDL_GPUTextureSamplerBinding* bindings, Uint32 num_bindings)
{
    SDL_BindGPUComputeSamplers(pass, first_slot, bindings, num_bindings);
}

void sdl_backend::push_compute_uniform_data(SDL_GPUCommandBuffer* cmd_buf,
                                            Uint32 slot, const void* data,
                                            Uint32 size)
{
    SDL_PushGPUComputeUniformData(cmd_buf, slot, data, size);
}

}  // namespace lumi
