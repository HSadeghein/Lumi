#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include <SDL3/SDL.h>
#include <SDL3_shadercross/SDL_shadercross.h>

namespace lumi {

// Owns the SDL window and GPU device, and is the sole place renderer.cpp is
// allowed to touch SDL directly - renderer.cpp calls only lumi:: functions
// (this class, plus the free functions in render_resources.hpp/gpu_upload.hpp),
// never a bare SDL_* symbol. Those other two files are themselves allowed to
// call SDL directly: they *are* the wrapping layer for asset upload, in the
// same way this class is the wrapping layer for pipelines/passes/draw calls.
//
// RAII: create() initialises SDL, opens the window, creates the GPU device and
// starts SDL_shadercross; the destructor undoes all of it in reverse. It is
// the root owner - everything GPU-side is created from its device and must be
// destroyed before it, which app guarantees by declaring it first.
//
// One of the few classes with a hand-written destructor and move operations
// (see CLAUDE.md): it owns process-wide SDL state rather than a single
// handle, so a moved-from instance must know not to shut SDL down.

// How the window is opened.
struct window_config {
    std::string title  = "SDL3 Platformer";
    uint32_t    width  = 2048;
    uint32_t    height = 1440;
    bool        hidden = false;
};

class sdl_backend {
   public:
    // Logs the failing step and returns empty on failure; whatever was set up
    // before it is torn down again.
    [[nodiscard]] static std::optional<sdl_backend> create(
        const window_config& config);

    sdl_backend(const sdl_backend&)            = delete;
    sdl_backend& operator=(const sdl_backend&) = delete;
    sdl_backend(sdl_backend&& other) noexcept;
    sdl_backend& operator=(sdl_backend&& other) noexcept;
    ~sdl_backend();

    SDL_Window*    window() const { return m_window; }
    SDL_GPUDevice* device() const { return m_device; }
    const char*    get_device_driver() const;

    // ---- Shader compilation (SDL_shadercross) ---------------------------
    // Shader file names resolve against get_shader_dir() (platform/platform.hpp).
    // `include_dir` is what the HLSL compiler resolves #include against; empty
    // means the shader includes nothing. `debug_name` is what the shader is
    // called in compiler diagnostics and in tools like RenderDoc; without it
    // DXC labels every error with its placeholder name, "hlsl.hlsl".
    SDL_GPUShader* compile_graphics_shader_hlsl(
        std::string const& source, std::string const& entry_point,
        SDL_ShaderCross_ShaderStage stage, uint32_t num_uniform_buffers,
        uint32_t num_storage_buffers = 0, uint32_t num_samplers = 0,
        std::string const& include_dir = {},
        std::string const& debug_name  = {});

    // Same, but reads the HLSL from `file_name` inside get_shader_dir() and
    // always resolves #include against get_shader_include_dir(). Returns
    // nullptr (after logging) if the file cannot be read.
    SDL_GPUShader* compile_graphics_shader_hlsl_file(
        std::string const& file_name, std::string const& entry_point,
        SDL_ShaderCross_ShaderStage stage, uint32_t num_uniform_buffers,
        uint32_t num_storage_buffers = 0, uint32_t num_samplers = 0);

    // Reads HLSL from `file_name` inside get_shader_dir(), resolving #include
    // against get_shader_include_dir(), and compiles it straight to a compute
    // pipeline. Unlike compile_graphics_shader_hlsl_file, the caller doesn't
    // pass resource counts: SDL_ShaderCross_ReflectComputeSPIRV reads them
    // straight off the compiled SPIR-V, which compute pipelines support and
    // graphics shader objects don't. Returns nullptr (after logging) if the
    // file can't be read or either compile step fails.
    SDL_GPUComputePipeline* compile_compute_pipeline_hlsl_file(
        std::string const& file_name, std::string const& entry_point);

    // ---- Pipelines ---------------------------------------------------------
    SDL_GPUTextureFormat get_swapchain_texture_format() const;

    SDL_GPUGraphicsPipeline* create_graphics_pipeline(
        const SDL_GPUGraphicsPipelineCreateInfo& info);

    // ---- Buffers / textures -------------------------------------------------
    SDL_GPUBuffer* create_buffer(const SDL_GPUBufferCreateInfo& info);

    SDL_GPUTransferBuffer* create_transfer_buffer(
        const SDL_GPUTransferBufferCreateInfo& info);
    void* map_transfer_buffer(SDL_GPUTransferBuffer* buffer, bool cycle);
    void  unmap_transfer_buffer(SDL_GPUTransferBuffer* buffer);

    SDL_GPUTexture* create_texture(const SDL_GPUTextureCreateInfo& info);
    // Whether a texture of `type` in `format` can be created with all of
    // `usage` at once on this device.
    bool texture_supports_format(SDL_GPUTextureFormat     format,
                                 SDL_GPUTextureType       type,
                                 SDL_GPUTextureUsageFlags usage) const;

    SDL_GPUSampler* create_sampler(const SDL_GPUSamplerCreateInfo& info);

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
    // Restricts the pass' following draws to the pixel rectangle at (x, y),
    // width x height: the viewport maps clip space onto it and the scissor
    // drops anything outside it. Draws into one region of a larger target -
    // a tile of the shadow atlas - set both.
    void set_viewport(SDL_GPURenderPass* pass, float x, float y, float width,
                      float height);
    void set_scissor(SDL_GPURenderPass* pass, int x, int y, int width,
                     int height);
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
    // Storage buffers readable from the fragment stage, bound starting at
    // `first_slot`. In HLSL they follow the stage's samplers in space2; see
    // LUMI_FRAGMENT_STRUCTURED_BUFFER.
    void bind_fragment_storage_buffers(SDL_GPURenderPass*    pass,
                                       Uint32                first_slot,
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
    // Issues `draw_count` non-indexed draws read from SDL_GPUIndirectDrawCommand
    // entries in `buffer` starting at `offset` bytes. The counts can come
    // from a compute pass, so the CPU never needs to know them.
    void draw_primitives_indirect(SDL_GPURenderPass* pass,
                                  SDL_GPUBuffer* buffer, Uint32 offset,
                                  Uint32 draw_count);
    // Texture/sampler pairs readable from the vertex stage, bound starting at
    // `first_slot` (HLSL register t/s N in space0, before the stage's storage
    // buffers).
    void bind_vertex_samplers(SDL_GPURenderPass* pass, Uint32 first_slot,
                              const SDL_GPUTextureSamplerBinding* bindings,
                              Uint32                              num_bindings);
    void push_vertex_uniform_data(SDL_GPUCommandBuffer* cmd_buf, Uint32 slot,
                                  const void* data, Uint32 size);
    // Fragment-stage counterpart of push_vertex_uniform_data; HLSL register
    // b`slot` in space3.
    void push_fragment_uniform_data(SDL_GPUCommandBuffer* cmd_buf, Uint32 slot,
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
    void bind_compute_storage_buffers(SDL_GPUComputePass*   pass,
                                      Uint32                first_slot,
                                      SDL_GPUBuffer* const* buffers,
                                      Uint32                num_buffers);
    void dispatch_compute(SDL_GPUComputePass* pass, Uint32 groupcount_x,
                          Uint32 groupcount_y, Uint32 groupcount_z);
    // Dispatches with the group counts read from three uints in `buffer` at
    // `offset` bytes, written by an earlier pass.
    void dispatch_compute_indirect(SDL_GPUComputePass* pass,
                                   SDL_GPUBuffer* buffer, Uint32 offset);
    // Texture/sampler pairs a compute kernel samples, bound starting at
    // `first_slot` (HLSL register t/s N in space0, before its storage
    // buffers).
    void bind_compute_samplers(SDL_GPUComputePass* pass, Uint32 first_slot,
                               const SDL_GPUTextureSamplerBinding* bindings,
                               Uint32 num_bindings);
    // Compute counterpart of push_vertex_uniform_data; HLSL register b`slot`
    // in space2.
    void push_compute_uniform_data(SDL_GPUCommandBuffer* cmd_buf, Uint32 slot,
                                   const void* data, Uint32 size);

   private:
    sdl_backend() = default;
    void release();

    // Whether this instance initialised SDL (and must quit it). False once
    // moved from.
    bool           m_owns_sdl         = false;
    bool           m_owns_shadercross = false;
    SDL_Window*    m_window           = nullptr;
    SDL_GPUDevice* m_device           = nullptr;
};
}  // namespace lumi
