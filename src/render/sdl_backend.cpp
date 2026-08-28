#include "sdl_backend.hpp"

namespace lumi {

bool sdl_backend::init(backend::backend_context context)
{
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        SDL_Log("SDL_Init failed: %s", SDL_GetError());
        return false;
    }

    window_ = SDL_CreateWindow(context.window_title.c_str(),
                               static_cast<int>(context.window_width),
                               static_cast<int>(context.window_height), 0);
    if (!window_) {
        SDL_Log("SDL_CreateWindow failed: %s", SDL_GetError());
        return false;
    }

    const SDL_GPUShaderFormat shader_format =
        SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL;
    constexpr bool use_debug_mode = false;
    device_ = SDL_CreateGPUDevice(shader_format, use_debug_mode, nullptr);
    if (!device_) {
        SDL_Log("SDL_CreateGPUDevice failed: %s", SDL_GetError());
        return false;
    }

    if (!SDL_ClaimWindowForGPUDevice(device_, window_)) {
        SDL_Log("SDL_ClaimWindowForGPUDevice failed: %s", SDL_GetError());
        return false;
    }

    if (!SDL_ShaderCross_Init()) {
        SDL_Log("SDL_ShaderCross_Init failed: %s", SDL_GetError());
        return false;
    }

    return true;
}

void sdl_backend::shutdown()
{
    SDL_ShaderCross_Quit();

    if (device_) {
        if (window_)
            SDL_ReleaseWindowFromGPUDevice(device_, window_);
        SDL_DestroyGPUDevice(device_);
        device_ = nullptr;
    }

    if (window_) {
        SDL_DestroyWindow(window_);
        window_ = nullptr;
    }

    SDL_Quit();
}

const char* sdl_backend::get_device_driver() const
{
    return SDL_GetGPUDeviceDriver(device_);
}

Uint64 sdl_backend::get_ticks()
{
    return SDL_GetTicks();
}

std::string sdl_backend::get_base_path()
{
    // SDL owns the returned string; it stays valid for the process lifetime.
    const char* base = SDL_GetBasePath();
    return base ? std::string(base) : std::string();
}

bool sdl_backend::poll_event(SDL_Event& event)
{
    return SDL_PollEvent(&event);
}

const bool* sdl_backend::get_keyboard_state(int* count) const
{
    return SDL_GetKeyboardState(count);
}

bool sdl_backend::compile_hlsl(std::string const& source,
                               std::string const& entry_point,
                               std::string const& target, void** bytecode,
                               size_t* bytecode_size)
{
    (void)target;
    SDL_ShaderCross_HLSL_Info hlsl_info = {
        .source       = source.c_str(),
        .entrypoint   = entry_point.c_str(),
        .include_dir  = "",
        .defines      = nullptr,
        .shader_stage = SDL_SHADERCROSS_SHADERSTAGE_COMPUTE,
        .props        = 0};
    *bytecode = SDL_ShaderCross_CompileSPIRVFromHLSL(&hlsl_info, bytecode_size);
    return *bytecode != nullptr;
}

SDL_GPUShader* sdl_backend::compile_graphics_shader_hlsl(
    std::string const& source, std::string const& entry_point,
    SDL_ShaderCross_ShaderStage stage, uint32_t num_uniform_buffers)
{
    SDL_ShaderCross_HLSL_Info hlsl_info{};
    hlsl_info.source       = source.c_str();
    hlsl_info.entrypoint   = entry_point.c_str();
    hlsl_info.include_dir  = nullptr;
    hlsl_info.defines      = nullptr;
    hlsl_info.shader_stage = stage;
    hlsl_info.props        = 0;

    size_t spirv_size = 0;
    void*  spirv = SDL_ShaderCross_CompileSPIRVFromHLSL(&hlsl_info, &spirv_size);
    if (!spirv) {
        SDL_Log("SDL_ShaderCross_CompileSPIRVFromHLSL failed: %s",
                SDL_GetError());
        return nullptr;
    }

    SDL_ShaderCross_SPIRV_Info spirv_info{};
    spirv_info.bytecode      = static_cast<const Uint8*>(spirv);
    spirv_info.bytecode_size = spirv_size;
    spirv_info.entrypoint    = entry_point.c_str();
    spirv_info.shader_stage  = stage;
    spirv_info.props         = 0;

    SDL_ShaderCross_GraphicsShaderResourceInfo resource_info{};
    resource_info.num_uniform_buffers = num_uniform_buffers;

    SDL_GPUShader* shader = SDL_ShaderCross_CompileGraphicsShaderFromSPIRV(
        device_, &spirv_info, &resource_info, 0);
    SDL_free(spirv);

    if (!shader)
        SDL_Log("SDL_ShaderCross_CompileGraphicsShaderFromSPIRV failed: %s",
                SDL_GetError());

    return shader;
}

SDL_GPUGraphicsPipeline* sdl_backend::create_graphics_pipeline(
    const SDL_GPUGraphicsPipelineCreateInfo& info)
{
    SDL_GPUGraphicsPipeline* pipeline =
        SDL_CreateGPUGraphicsPipeline(device_, &info);
    if (!pipeline)
        SDL_Log("SDL_CreateGPUGraphicsPipeline failed: %s", SDL_GetError());
    return pipeline;
}

void sdl_backend::release_graphics_pipeline(SDL_GPUGraphicsPipeline* pipeline)
{
    SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
}

SDL_GPUComputePipeline* sdl_backend::create_compute_pipeline(
    uint8_t* bytecode, size_t bytecode_size, std::string const& entry_point,
    SDL_GPUShaderFormat format, uint32_t samplers_count,
    uint32_t readonly_textures_count, uint32_t read_only_buffers_count,
    uint32_t rw_textures_count, uint32_t rw_buffers_count,
    uint32_t uniform_buffers_count, uint32_t thread_count_x,
    uint32_t thread_count_y, uint32_t thread_count_z)
{
    SDL_GPUComputePipelineCreateInfo create_info = {
        .code_size                      = bytecode_size,
        .code                           = bytecode,
        .entrypoint                     = entry_point.c_str(),
        .format                         = format,
        .num_samplers                   = samplers_count,
        .num_readonly_storage_textures  = readonly_textures_count,
        .num_readonly_storage_buffers   = read_only_buffers_count,
        .num_readwrite_storage_textures = rw_textures_count,
        .num_readwrite_storage_buffers  = rw_buffers_count,
        .num_uniform_buffers            = uniform_buffers_count,
        .threadcount_x                  = thread_count_x,
        .threadcount_y                  = thread_count_y,
        .threadcount_z                  = thread_count_z,
        .props                          = 0};

    return SDL_CreateGPUComputePipeline(device_, &create_info);
}

void sdl_backend::release_compute_pipeline(SDL_GPUComputePipeline* pipeline)
{
    SDL_ReleaseGPUComputePipeline(device_, pipeline);
}

void sdl_backend::bind_compute_pass(SDL_GPUComputePass*     pass,
                                    SDL_GPUComputePipeline* pipeline,
                                    uint32_t                group_count_x,
                                    uint32_t                group_count_y,
                                    uint32_t                group_count_z)
{
    SDL_BindGPUComputePipeline(pass, pipeline);
    SDL_DispatchGPUCompute(pass, group_count_x, group_count_y, group_count_z);
    SDL_EndGPUComputePass(pass);
}

SDL_GPUShader* sdl_backend::create_shader(const SDL_GPUShaderCreateInfo& info)
{
    return SDL_CreateGPUShader(device_, &info);
}

void sdl_backend::release_shader(SDL_GPUShader* shader)
{
    SDL_ReleaseGPUShader(device_, shader);
}

SDL_GPUBuffer* sdl_backend::create_buffer(const SDL_GPUBufferCreateInfo& info)
{
    return SDL_CreateGPUBuffer(device_, &info);
}

void sdl_backend::release_buffer(SDL_GPUBuffer* buffer)
{
    SDL_ReleaseGPUBuffer(device_, buffer);
}

SDL_GPUTransferBuffer* sdl_backend::create_transfer_buffer(
    const SDL_GPUTransferBufferCreateInfo& info)
{
    return SDL_CreateGPUTransferBuffer(device_, &info);
}

void sdl_backend::release_transfer_buffer(SDL_GPUTransferBuffer* buffer)
{
    SDL_ReleaseGPUTransferBuffer(device_, buffer);
}

void* sdl_backend::map_transfer_buffer(SDL_GPUTransferBuffer* buffer, bool cycle)
{
    return SDL_MapGPUTransferBuffer(device_, buffer, cycle);
}

void sdl_backend::unmap_transfer_buffer(SDL_GPUTransferBuffer* buffer)
{
    SDL_UnmapGPUTransferBuffer(device_, buffer);
}

SDL_GPUTexture* sdl_backend::create_texture(const SDL_GPUTextureCreateInfo& info)
{
    return SDL_CreateGPUTexture(device_, &info);
}

void sdl_backend::release_texture(SDL_GPUTexture* texture)
{
    SDL_ReleaseGPUTexture(device_, texture);
}

SDL_GPUCommandBuffer* sdl_backend::acquire_command_buffer()
{
    SDL_GPUCommandBuffer* cmd_buf = SDL_AcquireGPUCommandBuffer(device_);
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
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd_buf, window_, texture,
                                               width, height)) {
        SDL_Log("SDL_WaitAndAcquireGPUSwapchainTexture failed: %s",
                SDL_GetError());
        return false;
    }
    return true;
}

SDL_GPUTextureFormat sdl_backend::get_swapchain_texture_format() const
{
    return SDL_GetGPUSwapchainTextureFormat(device_, window_);
}

void sdl_backend::get_window_size_in_pixels(int* width, int* height) const
{
    SDL_GetWindowSizeInPixels(window_, width, height);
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

void sdl_backend::upload_to_texture(SDL_GPUCopyPass*                  pass,
                                    const SDL_GPUTextureTransferInfo& source,
                                    const SDL_GPUTextureRegion& destination,
                                    bool                        cycle)
{
    SDL_UploadToGPUTexture(pass, &source, &destination, cycle);
}

SDL_GPURenderPass* sdl_backend::begin_render_pass(
    SDL_GPUCommandBuffer*                cmd_buf,
    const SDL_GPUColorTargetInfo*        color_targets,
    Uint32                               num_color_targets,
    const SDL_GPUDepthStencilTargetInfo* depth_target)
{
    return SDL_BeginGPURenderPass(cmd_buf, color_targets, num_color_targets,
                                  depth_target);
}

void sdl_backend::end_render_pass(SDL_GPURenderPass* pass)
{
    SDL_EndGPURenderPass(pass);
}

void sdl_backend::bind_graphics_pipeline(SDL_GPURenderPass*       pass,
                                         SDL_GPUGraphicsPipeline* pipeline)
{
    SDL_BindGPUGraphicsPipeline(pass, pipeline);
}

void sdl_backend::bind_vertex_buffers(SDL_GPURenderPass* pass,
                                      Uint32             first_slot,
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

void sdl_backend::draw_indexed_primitives(
    SDL_GPURenderPass* pass, Uint32 num_indices, Uint32 num_instances,
    Uint32 first_index, Sint32 vertex_offset, Uint32 first_instance)
{
    SDL_DrawGPUIndexedPrimitives(pass, num_indices, num_instances, first_index,
                                 vertex_offset, first_instance);
}

void sdl_backend::draw_primitives(SDL_GPURenderPass* pass, Uint32 num_vertices,
                                  Uint32 num_instances, Uint32 first_vertex,
                                  Uint32 first_instance)
{
    SDL_DrawGPUPrimitives(pass, num_vertices, num_instances, first_vertex,
                          first_instance);
}

void sdl_backend::push_vertex_uniform_data(SDL_GPUCommandBuffer* cmd_buf,
                                           Uint32 slot, const void* data,
                                           Uint32 size)
{
    SDL_PushGPUVertexUniformData(cmd_buf, slot, data, size);
}

}  // namespace lumi
