#pragma once

#include <cstdint>
#include <string>

#include "backend.hpp"
#include <SDL3/SDL.h>
#include <SDL3_shadercross/SDL_shadercross.h>

namespace lumi {

// Owns the SDL window and GPU device, and is the sole place in the codebase
// that calls into SDL directly. Everything else (renderer, render_resources,
// input, app) goes through this class instead of touching SDL_* itself.
class sdl_backend : public backend {
   public:
    bool init(backend_context context) override;
    void shutdown() override;

    SDL_Window*    window() const { return window_; }
    SDL_GPUDevice* device() const { return device_; }
    const char*    get_device_driver() const;

    // ---- Timing / events -----------------------------------------------
    static Uint64 get_ticks();
    // Directory the executable lives in, with a trailing separator. Asset paths
    // are built from this rather than the working directory, which depends on
    // how the game was launched.
    static std::string get_base_path();
    bool          poll_event(SDL_Event& event);
    const bool*   get_keyboard_state(int* count) const;

    // ---- Shader compilation (SDL_shadercross) ---------------------------
    bool compile_hlsl(std::string const& source, std::string const& entry_point,
                      std::string const& target, void** bytecode,
                      size_t* bytecode_size);
    SDL_GPUShader* compile_graphics_shader_hlsl(
        std::string const& source, std::string const& entry_point,
        SDL_ShaderCross_ShaderStage stage, uint32_t num_uniform_buffers);

    // ---- Pipelines / shaders ---------------------------------------------
    SDL_GPUGraphicsPipeline* create_graphics_pipeline(
        const SDL_GPUGraphicsPipelineCreateInfo& info);
    void release_graphics_pipeline(SDL_GPUGraphicsPipeline* pipeline);

    SDL_GPUComputePipeline* create_compute_pipeline(
        uint8_t* bytecode, size_t bytecode_size,
        std::string const& entry_point, SDL_GPUShaderFormat format,
        uint32_t samplers_count, uint32_t readonly_textures_count,
        uint32_t read_only_buffers_count, uint32_t rw_textures_count,
        uint32_t rw_buffers_count, uint32_t uniform_buffers_count,
        uint32_t thread_count_x, uint32_t thread_count_y,
        uint32_t thread_count_z);
    void release_compute_pipeline(SDL_GPUComputePipeline* pipeline);

    void bind_compute_pass(SDL_GPUComputePass*     pass,
                           SDL_GPUComputePipeline* pipeline,
                           uint32_t group_count_x, uint32_t group_count_y,
                           uint32_t group_count_z);

    SDL_GPUShader* create_shader(const SDL_GPUShaderCreateInfo& info);
    void           release_shader(SDL_GPUShader* shader);

    // ---- Buffers / textures -----------------------------------------------
    SDL_GPUBuffer* create_buffer(const SDL_GPUBufferCreateInfo& info);
    void           release_buffer(SDL_GPUBuffer* buffer);

    SDL_GPUTransferBuffer* create_transfer_buffer(
        const SDL_GPUTransferBufferCreateInfo& info);
    void  release_transfer_buffer(SDL_GPUTransferBuffer* buffer);
    void* map_transfer_buffer(SDL_GPUTransferBuffer* buffer, bool cycle);
    void  unmap_transfer_buffer(SDL_GPUTransferBuffer* buffer);

    SDL_GPUTexture* create_texture(const SDL_GPUTextureCreateInfo& info);
    void            release_texture(SDL_GPUTexture* texture);

    // ---- Command buffer / passes -------------------------------------------
    SDL_GPUCommandBuffer* acquire_command_buffer();
    bool                  submit_command_buffer(SDL_GPUCommandBuffer* cmd_buf);
    void                  cancel_command_buffer(SDL_GPUCommandBuffer* cmd_buf);
    bool wait_and_acquire_swapchain_texture(SDL_GPUCommandBuffer* cmd_buf,
                                            SDL_GPUTexture**      texture,
                                            Uint32* width, Uint32* height);

    SDL_GPUTextureFormat get_swapchain_texture_format() const;
    void get_window_size_in_pixels(int* width, int* height) const;

    SDL_GPUCopyPass* begin_copy_pass(SDL_GPUCommandBuffer* cmd_buf);
    void             end_copy_pass(SDL_GPUCopyPass* pass);
    void upload_to_buffer(SDL_GPUCopyPass*                     pass,
                          const SDL_GPUTransferBufferLocation& source,
                          const SDL_GPUBufferRegion& destination, bool cycle);
    void upload_to_texture(SDL_GPUCopyPass*                  pass,
                           const SDL_GPUTextureTransferInfo& source,
                           const SDL_GPUTextureRegion& destination, bool cycle);

    SDL_GPURenderPass* begin_render_pass(
        SDL_GPUCommandBuffer* cmd_buf,
        const SDL_GPUColorTargetInfo* color_targets, Uint32 num_color_targets,
        const SDL_GPUDepthStencilTargetInfo* depth_target);
    void end_render_pass(SDL_GPURenderPass* pass);
    void bind_graphics_pipeline(SDL_GPURenderPass*       pass,
                                SDL_GPUGraphicsPipeline* pipeline);
    void bind_vertex_buffers(SDL_GPURenderPass* pass, Uint32 first_slot,
                             const SDL_GPUBufferBinding* bindings,
                             Uint32                      num_bindings);
    void bind_index_buffer(SDL_GPURenderPass*          pass,
                           const SDL_GPUBufferBinding& binding,
                           SDL_GPUIndexElementSize     element_size);
    void draw_indexed_primitives(SDL_GPURenderPass* pass, Uint32 num_indices,
                                 Uint32 num_instances, Uint32 first_index,
                                 Sint32 vertex_offset, Uint32 first_instance);
    void draw_primitives(SDL_GPURenderPass* pass, Uint32 num_vertices,
                         Uint32 num_instances, Uint32 first_vertex,
                         Uint32 first_instance);
    void push_vertex_uniform_data(SDL_GPUCommandBuffer* cmd_buf, Uint32 slot,
                                  const void* data, Uint32 size);

   private:
    SDL_Window*    window_ = nullptr;
    SDL_GPUDevice* device_ = nullptr;
};
}  // namespace lumi
