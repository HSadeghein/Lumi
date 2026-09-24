#pragma once

#include <cstdint>
#include <string>

#include <SDL3/SDL.h>
#include <SDL3_shadercross/SDL_shadercross.h>
#include "backend.hpp"

namespace lumi {

// Owns the SDL window and GPU device, and is the sole place renderer.cpp is
// allowed to touch SDL directly - renderer.cpp calls only lumi:: functions
// (this class, plus the free functions in render_resources.hpp/gpu_upload.hpp),
// never a bare SDL_* symbol. Those other two files are themselves allowed to
// call SDL directly: they *are* the wrapping layer for asset upload, in the
// same way this class is the wrapping layer for pipelines/passes/draw calls.
class sdl_backend : public backend {
   public:
    bool init(backend_context context) override;
    void shutdown() override;

    SDL_Window*    window() const { return m_window; }
    SDL_GPUDevice* device() const { return m_device; }
    const char*    get_device_driver() const;

    // ---- Timing / platform -----------------------------------------------
    static Uint64 get_ticks();
    // Directory the executable lives in, with a trailing separator. Asset paths
    // are built from this rather than the working directory, which depends on
    // how the game was launched.
    static std::string get_base_path();

    // ---- Shader compilation (SDL_shadercross) ---------------------------
    // Directory assets/shaders is staged into next to the executable; shader
    // file names passed to compile_graphics_shader_hlsl_file resolve here.
    static std::string get_shader_dir();

    // Directory the shared CPU/GPU headers (src/shared) are staged into next to
    // the executable; pass it as `include_dir` so a shader can #include them.
    static std::string get_shader_include_dir();

    // `include_dir` is what the HLSL compiler resolves #include against; empty
    // means the shader includes nothing. `debug_name` is what the shader is
    // called in compiler diagnostics and in tools like RenderDoc; without it
    // DXC labels every error with its placeholder name, "hlsl.hlsl".
    SDL_GPUShader* compile_graphics_shader_hlsl(
        std::string const& source, std::string const& entry_point,
        SDL_ShaderCross_ShaderStage stage, uint32_t num_uniform_buffers,
        uint32_t num_storage_buffers = 0, uint32_t num_samplers = 0,
        std::string const& include_dir = {},
        std::string const& debug_name = {});

    // Same, but reads the HLSL from `file_name` inside get_shader_dir() and
    // always resolves #include against get_shader_include_dir(). Returns
    // nullptr (after logging) if the file cannot be read.
    SDL_GPUShader* compile_graphics_shader_hlsl_file(
        std::string const& file_name, std::string const& entry_point,
        SDL_ShaderCross_ShaderStage stage, uint32_t num_uniform_buffers,
        uint32_t num_storage_buffers = 0, uint32_t num_samplers = 0);
    void release_shader(SDL_GPUShader* shader);

    // Reads HLSL from `file_name` inside get_shader_dir(), resolving #include
    // against get_shader_include_dir(), and compiles it straight to a compute
    // pipeline. Unlike compile_graphics_shader_hlsl_file, the caller doesn't
    // pass resource counts: SDL_ShaderCross_ReflectComputeSPIRV reads them
    // straight off the compiled SPIR-V, which compute pipelines support and
    // graphics shader objects don't. Returns nullptr (after logging) if the
    // file can't be read or either compile step fails.
    SDL_GPUComputePipeline* compile_compute_pipeline_hlsl_file(
        std::string const& file_name, std::string const& entry_point);
    void release_compute_pipeline(SDL_GPUComputePipeline* pipeline);

    // ---- Pipelines ---------------------------------------------------------
    SDL_GPUTextureFormat get_swapchain_texture_format() const;

    SDL_GPUGraphicsPipeline* create_graphics_pipeline(
        const SDL_GPUGraphicsPipelineCreateInfo& info);
    void release_graphics_pipeline(SDL_GPUGraphicsPipeline* pipeline);

    // ---- Buffers / textures -------------------------------------------------
    SDL_GPUBuffer* create_buffer(const SDL_GPUBufferCreateInfo& info);
    void           release_buffer(SDL_GPUBuffer* buffer);

    SDL_GPUTransferBuffer* create_transfer_buffer(
        const SDL_GPUTransferBufferCreateInfo& info);
    void  release_transfer_buffer(SDL_GPUTransferBuffer* buffer);
    void* map_transfer_buffer(SDL_GPUTransferBuffer* buffer, bool cycle);
    void  unmap_transfer_buffer(SDL_GPUTransferBuffer* buffer);

    SDL_GPUTexture* create_texture(const SDL_GPUTextureCreateInfo& info);
    void            release_texture(SDL_GPUTexture* texture);

    SDL_GPUSampler* create_sampler(const SDL_GPUSamplerCreateInfo& info);
    void            release_sampler(SDL_GPUSampler* sampler);

    // ---- Command buffer / passes ---------------------------------------------
    SDL_GPUCommandBuffer* acquire_command_buffer();
    bool                  submit_command_buffer(SDL_GPUCommandBuffer* cmd_buf);
    void                  cancel_command_buffer(SDL_GPUCommandBuffer* cmd_buf);
    bool wait_and_acquire_swapchain_texture(SDL_GPUCommandBuffer* cmd_buf,
                                            SDL_GPUTexture**      texture,
                                            Uint32* width, Uint32* height);
    void get_window_size_in_pixels(int* width, int* height) const;
    // Captures the cursor and reports motion as unbounded deltas instead of
    // clamped screen positions, and hides the cursor - what a free-fly camera
    // wants while active.
    void set_relative_mouse_mode(bool enabled);

    SDL_GPUCopyPass* begin_copy_pass(SDL_GPUCommandBuffer* cmd_buf);
    void             end_copy_pass(SDL_GPUCopyPass* pass);
    void upload_to_buffer(SDL_GPUCopyPass*                     pass,
                          const SDL_GPUTransferBufferLocation& source,
                          const SDL_GPUBufferRegion& destination, bool cycle);

    SDL_GPURenderPass* begin_render_pass(
        SDL_GPUCommandBuffer*         cmd_buf,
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
    // Storage buffers readable from the vertex stage (e.g. per-draw object
    // constants indexed by an instance-rate draw id), bound starting at
    // `first_slot` — the register space HLSL vertex storage buffers share
    // with samplers/storage textures, separate from uniform buffer slots.
    void bind_vertex_storage_buffers(SDL_GPURenderPass* pass, Uint32 first_slot,
                                     SDL_GPUBuffer* const* buffers,
                                     Uint32                num_buffers);
    // Texture/sampler pairs readable from the fragment stage, bound starting
    // at `first_slot` (HLSL register t/s N in space2).
    void bind_fragment_samplers(SDL_GPURenderPass* pass, Uint32 first_slot,
                                const SDL_GPUTextureSamplerBinding* bindings,
                                Uint32 num_bindings);
    void draw_indexed_primitives(SDL_GPURenderPass* pass, Uint32 num_indices,
                                 Uint32 num_instances, Uint32 first_index,
                                 Sint32 vertex_offset, Uint32 first_instance);
    // Issues `draw_count` indexed draws read from `SDL_GPUIndexedIndirectDrawCommand`
    // entries packed in `buffer` starting at `offset` bytes — one bind, many
    // draws, each with its own index/vertex range and first_instance.
    void draw_indexed_primitives_indirect(SDL_GPURenderPass* pass,
                                          SDL_GPUBuffer* buffer, Uint32 offset,
                                          Uint32 draw_count);
    void draw_primitives(SDL_GPURenderPass* pass, Uint32 num_vertices,
                         Uint32 num_instances, Uint32 first_vertex,
                         Uint32 first_instance);
    void push_vertex_uniform_data(SDL_GPUCommandBuffer* cmd_buf, Uint32 slot,
                                  const void* data, Uint32 size);

    // A compute pass takes read-write storage bindings instead of color/depth
    // targets, so it gets its own begin/end pair rather than reusing
    // begin_render_pass - the two are never interchangeable at a call site,
    // since the caller always knows statically which kind of work it's doing.
    SDL_GPUComputePass* begin_compute_pass(
        SDL_GPUCommandBuffer*                        cmd_buf,
        const SDL_GPUStorageTextureReadWriteBinding* storage_textures,
        Uint32                                       num_storage_textures,
        const SDL_GPUStorageBufferReadWriteBinding*  storage_buffers,
        Uint32                                       num_storage_buffers);
    void end_compute_pass(SDL_GPUComputePass* pass);
    void bind_compute_pipeline(SDL_GPUComputePass*     pass,
                               SDL_GPUComputePipeline* pipeline);
    void bind_compute_storage_buffers(SDL_GPUComputePass* pass,
                                      Uint32 first_slot,
                                      SDL_GPUBuffer* const* buffers,
                                      Uint32                num_buffers);
    void dispatch_compute(SDL_GPUComputePass* pass, Uint32 groupcount_x,
                         Uint32 groupcount_y, Uint32 groupcount_z);

   private:
    SDL_Window*    m_window = nullptr;
    SDL_GPUDevice* m_device = nullptr;
};
}  // namespace lumi
