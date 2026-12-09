#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "core/profiler.hpp"
#include "render/gpu.hpp"

struct SDL_Window;

namespace lumi {

// How the swapchain waits for the display.
//
// Adding a value touches: PRESENT_MODE_NAMES below, the --present option
// (app/app_options.cpp) and choose_present_mode (render/vk_device.cpp).
enum class present_mode : uint32_t { vsync, mailbox, immediate };
inline constexpr uint32_t    PRESENT_MODE_COUNT                     = 3;
inline constexpr const char* PRESENT_MODE_NAMES[PRESENT_MODE_COUNT] = {
    "vsync", "mailbox", "immediate"};

// How the window and the device are opened.
struct window_config {
    std::string title  = "Lumi";
    uint32_t    width  = 2048;
    uint32_t    height = 1440;
    // No visible window, and no swapchain at all: frames render offscreen,
    // which is what headless checks and screenshots need.
    bool hidden = false;
    // Enables the Khronos validation layer with synchronization validation.
    // Every error is logged and counted; see validation_error_count().
    bool         validate = false;
    present_mode present  = present_mode::vsync;
};

// Owns the SDL window and the Vulkan device - instance, physical and logical
// device, queue, memory allocator, swapchain, the per-frame command buffers
// and descriptor pools, the shader compiler and its on-disk cache, and the
// GPU timestamp queries the profiler reads. It is the only place renderer
// code reaches the GPU through: every SDL_GPU-style call below is recorded
// as Vulkan commands (render/vk_*.cpp, written on vulkan_raii.hpp).
//
// Binding model: bindless (see shared/shader_shared.h). Every texture,
// sampler and storage buffer is written into one global descriptor set when
// it is created; every pipeline shares one layout, and the set is bound once
// per command buffer. The bind_* calls take the slot numbers the shaders'
// LUMI_* declarations use, per stage, and record heap indices; at a draw or
// dispatch whose bindings changed, those go to the GPU as a small table in
// the frame's uniform ring. Uniform data pushed with push_*_uniform_data
// stays bound for the rest of the command buffer, like SDL_GPU's did;
// textures, samplers and storage buffers are bound per pass.
//
// Synchronization: per resource, from what each pass writes. Every texture
// and buffer remembers its last use; a pass's targets, a compute pass's
// storage textures and buffers and a copy's destinations get a barrier from
// that use when one is needed (a write on either side, or a new layout), and
// go back to rest when the pass ends: readable by every stage, sampleable
// textures in a read-only layout. So whatever a pass only reads needs no
// barrier at all. Reads and writes inside one compute pass are not ordered
// against each other - as with SDL_GPU, a kernel that reads what another
// wrote goes in a pass of its own.
//
// RAII: create() does everything in order and returns empty when a step
// fails; the destructor waits for the GPU and tears down in reverse. One of
// the few classes with hand-written moves (see CLAUDE.md): the device state
// lives in one heap block so its address - which every gpu_resource keeps -
// survives moving this wrapper.
class vulkan_backend {
   public:
    [[nodiscard]] static std::optional<vulkan_backend> create(
        const window_config& config);

    vulkan_backend(const vulkan_backend&)            = delete;
    vulkan_backend& operator=(const vulkan_backend&) = delete;
    vulkan_backend(vulkan_backend&& other) noexcept;
    vulkan_backend& operator=(vulkan_backend&& other) noexcept;
    ~vulkan_backend();

    [[nodiscard]] SDL_Window* window() const { return m_window; }
    [[nodiscard]] gpu_device* device() const { return m_device.get(); }
    // GPU name, driver and API version, for the log and the profiler panel.
    [[nodiscard]] const char* get_device_driver() const;
    // Validation-layer errors reported so far (0 when not validating).
    [[nodiscard]] uint32_t validation_error_count() const;
    // Blocks until the GPU is idle.
    void wait_idle();

    // ---- Shaders ---------------------------------------------------------
    // Compiles `file_name` (in get_shader_dir(), #include resolved against
    // get_shader_include_dir()) to SPIR-V with Slang, or loads it from the
    // shader cache when neither it nor anything it includes changed since.
    // Returns nullptr after logging the compiler's errors.
    vk_shader* compile_shader(const char* file_name, const char* entry_point,
                              gpu_shader_stage stage);
    // The same for a compute kernel, built straight into a pipeline.
    vk_compute_pipeline* compile_compute_pipeline(const char* file_name,
                                                  const char* entry_point);
    // Shaders compiled and loaded from the cache since startup.
    [[nodiscard]] uint32_t shaders_compiled() const;
    [[nodiscard]] uint32_t shaders_cached() const;

    // ---- Pipelines -------------------------------------------------------
    // The format post renders into: the swapchain's, or B8G8R8A8_UNORM
    // without one. Always UNORM: post/post.hlsl encodes sRGB itself.
    [[nodiscard]] VkFormat get_swapchain_texture_format() const;
    vk_graphics_pipeline*  create_graphics_pipeline(
        const gpu_graphics_pipeline_desc& desc);

    // ---- Buffers / textures ---------------------------------------------
    vk_buffer* create_buffer(const gpu_buffer_desc& desc);
    vk_buffer* create_transfer_buffer(gpu_transfer_usage usage, uint32_t size);
    // A pointer to the buffer's bytes. With `cycle`, an upload buffer hands
    // out this frame's copy (see gpu_transfer_usage::upload). Transfer
    // buffers stay mapped; there is nothing to unmap.
    void* map_transfer_buffer(vk_buffer* buffer, bool cycle);

    vk_texture* create_texture(const gpu_texture_desc& desc);
    // Whether a texture of `type` in `format` can be created with all of
    // `usage` at once on this device.
    [[nodiscard]] bool texture_supports_format(VkFormat          format,
                                               gpu_texture_type  type,
                                               gpu_texture_usage usage) const;
    vk_sampler*        create_sampler(const gpu_sampler_desc& desc);

    // ---- Bindless indices ------------------------------------------------
    // Where a resource sits in the bindless heap, for shaders that index it
    // from their own data (LUMI_TEXTURE2D_HEAP and friends in
    // shared/shader_shared.h) rather than through a bound slot. Fixed for the
    // resource's life. 0 - the heap's harmless stand-in - for null or for a
    // resource without the usage (a texture that cannot be sampled, a buffer
    // without GPU_BUFFERUSAGE_STORAGE).
    [[nodiscard]] static uint32_t texture_index(const vk_texture* texture);
    [[nodiscard]] static uint32_t sampler_index(const vk_sampler* sampler);
    [[nodiscard]] static uint32_t buffer_index(const vk_buffer* buffer);

    // ---- Frames ------------------------------------------------------------
    // Starts the next frame: waits until the GPU has finished the frame that
    // last used this slot, frees what was released meanwhile, reads back its
    // timestamps, and opens a command buffer. One per frame.
    vk_command_buffer* acquire_command_buffer();
    // Ends and submits the frame, and presents the swapchain image if one
    // was acquired. Returns false when the GPU rejected the submit.
    bool submit_command_buffer(vk_command_buffer* cmd);
    // Submits like submit_command_buffer, then blocks until the GPU has
    // finished it - for screenshots, never for a frame that must be fast.
    bool submit_command_buffer_and_wait(vk_command_buffer* cmd);
    // Ends the frame without drawing anything (still submitted, empty, so
    // the frame slot stays in step).
    void cancel_command_buffer(vk_command_buffer* cmd);
    // The swapchain image to draw this frame into, and its size. `texture`
    // is null - and the call still succeeds - when there is nothing to show:
    // no swapchain (hidden), a minimized window, or a swapchain that is being
    // recreated after a resize.
    bool wait_and_acquire_swapchain_texture(vk_command_buffer* cmd,
                                            vk_texture**       texture,
                                            uint32_t* width, uint32_t* height);
    void get_window_size_in_pixels(int* width, int* height) const;
    void set_relative_mouse_mode(bool enabled);

    // ---- Copy pass -------------------------------------------------------
    vk_copy_pass* begin_copy_pass(vk_command_buffer* cmd);
    void          end_copy_pass(vk_copy_pass* pass);
    // Copies `size` bytes from this frame's copy of `source` (an upload
    // transfer buffer) into `destination`.
    void upload_to_buffer(vk_copy_pass* pass, vk_buffer* source,
                          uint32_t source_offset, vk_buffer* destination,
                          uint32_t destination_offset, uint32_t size);
    // Copies a whole 2D texture into a download transfer buffer, rows
    // tightly packed.
    void download_from_texture(vk_copy_pass* pass, vk_texture* source,
                               vk_buffer* destination);

    // ---- Render pass -----------------------------------------------------
    vk_render_pass* begin_render_pass(vk_command_buffer*      cmd,
                                      const gpu_color_target* color_targets,
                                      uint32_t color_target_count,
                                      const gpu_depth_target* depth_target);
    void            end_render_pass(vk_render_pass* pass);
    // Restricts the following draws to the rectangle at (x, y), width x
    // height, in pixels from the top-left corner. Each pass starts covering
    // its whole target.
    void set_viewport(vk_render_pass* pass, float x, float y, float width,
                      float height);
    void set_scissor(vk_render_pass* pass, int x, int y, int width, int height);
    void bind_graphics_pipeline(vk_render_pass*       pass,
                                vk_graphics_pipeline* pipeline);
    void bind_vertex_buffers(vk_render_pass* pass, uint32_t first_slot,
                             const gpu_buffer_binding* bindings,
                             uint32_t                  count);
    // 32-bit indices: the only kind the mesh arenas hold.
    void bind_index_buffer(vk_render_pass*           pass,
                           const gpu_buffer_binding& binding);
    // Storage buffers (StructuredBuffer) a stage reads, from `first_slot`
    // in their order among that stage's storage buffers.
    void bind_vertex_storage_buffers(vk_render_pass* pass, uint32_t first_slot,
                                     vk_buffer* const* buffers, uint32_t count);
    void bind_fragment_storage_buffers(vk_render_pass*   pass,
                                       uint32_t          first_slot,
                                       vk_buffer* const* buffers,
                                       uint32_t          count);
    // Texture/sampler pairs a stage samples, from `first_slot`.
    void bind_vertex_samplers(vk_render_pass* pass, uint32_t first_slot,
                              const gpu_texture_sampler_binding* bindings,
                              uint32_t                           count);
    void bind_fragment_samplers(vk_render_pass* pass, uint32_t first_slot,
                                const gpu_texture_sampler_binding* bindings,
                                uint32_t                           count);
    void draw_primitives(vk_render_pass* pass, uint32_t vertex_count,
                         uint32_t instance_count, uint32_t first_vertex,
                         uint32_t first_instance);
    void draw_indexed_primitives(vk_render_pass* pass, uint32_t index_count,
                                 uint32_t instance_count, uint32_t first_index,
                                 int32_t  vertex_offset,
                                 uint32_t first_instance);
    // `draw_count` draws read from gpu_indirect_command records packed in
    // `buffer` from `offset` bytes; the counts can come from a compute pass.
    void draw_primitives_indirect(vk_render_pass* pass, vk_buffer* buffer,
                                  uint32_t offset, uint32_t draw_count);
    void draw_indexed_primitives_indirect(vk_render_pass* pass,
                                          vk_buffer* buffer, uint32_t offset,
                                          uint32_t draw_count);

    // ---- Uniform data ----------------------------------------------------
    // Copies `size` bytes into this frame's uniform ring and binds them as
    // register(b`slot`) of the stage, for every following draw or dispatch
    // in the command buffer until pushed again.
    void push_vertex_uniform_data(vk_command_buffer* cmd, uint32_t slot,
                                  const void* data, uint32_t size);
    void push_fragment_uniform_data(vk_command_buffer* cmd, uint32_t slot,
                                    const void* data, uint32_t size);
    void push_compute_uniform_data(vk_command_buffer* cmd, uint32_t slot,
                                   const void* data, uint32_t size);

    // ---- Compute pass ----------------------------------------------------
    // Opens a compute pass whose kernels write `storage_textures`
    // (RWTexture, space1 u0..) and `storage_buffers` (RWStructuredBuffer,
    // following them).
    vk_compute_pass* begin_compute_pass(vk_command_buffer* cmd,
                                        vk_texture* const* storage_textures,
                                        uint32_t           texture_count,
                                        vk_buffer* const*  storage_buffers,
                                        uint32_t           buffer_count);
    void             end_compute_pass(vk_compute_pass* pass);
    void             bind_compute_pipeline(vk_compute_pass*     pass,
                                           vk_compute_pipeline* pipeline);
    // Read-only storage buffers (space0, after the sampled textures).
    void bind_compute_storage_buffers(vk_compute_pass*  pass,
                                      uint32_t          first_slot,
                                      vk_buffer* const* buffers,
                                      uint32_t          count);
    // Texture/sampler pairs (space0 t/s N).
    void bind_compute_samplers(vk_compute_pass* pass, uint32_t first_slot,
                               const gpu_texture_sampler_binding* bindings,
                               uint32_t                           count);
    void dispatch_compute(vk_compute_pass* pass, uint32_t groups_x,
                          uint32_t groups_y, uint32_t groups_z);
    // Group counts read from three uints at `offset` bytes in `buffer`.
    void dispatch_compute_indirect(vk_compute_pass* pass, vk_buffer* buffer,
                                   uint32_t offset);

    // ---- Profiling -------------------------------------------------------
    // Opens a GPU timing zone: a timestamp now, and one at the matching
    // end_gpu_zone. Zones nest, may span passes, and also label the
    // commands for capture tools. `name` must outlive the frame (a literal).
    void begin_gpu_zone(vk_command_buffer* cmd, const char* name);
    void end_gpu_zone(vk_command_buffer* cmd);
    // The newest GPU frame whose timestamps came back, if one arrived since
    // the last call; frames reach it GPU_FRAMES_IN_FLIGHT frames late.
    bool take_gpu_frame(profiler_frame& out);
    // What the last submitted frame recorded.
    [[nodiscard]] const gpu_frame_stats& last_frame_stats() const;
    // Memory use per heap, from the allocator's budget query.
    [[nodiscard]] gpu_memory_stats memory_stats() const;
    // Swapchain and frame facts for the profiler panel.
    [[nodiscard]] uint32_t     swapchain_image_count() const;
    [[nodiscard]] present_mode current_present_mode() const;

   private:
    vulkan_backend() = default;
    void release();

    // Whether this instance initialised SDL (and must quit it). False once
    // moved from.
    bool        m_owns_sdl = false;
    SDL_Window* m_window   = nullptr;
    // Every Vulkan object, in the order they are destroyed (reverse of
    // declaration inside gpu_device). Heap-allocated so its address is
    // stable: gpu_resource keeps it.
    std::unique_ptr<gpu_device> m_device;
};

// Times the enclosing scope as one GPU zone. A scope guard, never stored.
struct gpu_zone {
    gpu_zone(vulkan_backend& b, vk_command_buffer* c, const char* name)
        : backend(b), cmd(c)
    {
        backend.begin_gpu_zone(cmd, name);
    }
    ~gpu_zone() { backend.end_gpu_zone(cmd); }
    gpu_zone(const gpu_zone&)            = delete;
    gpu_zone& operator=(const gpu_zone&) = delete;
    gpu_zone(gpu_zone&&)                 = delete;
    gpu_zone& operator=(gpu_zone&&)      = delete;

    vulkan_backend&    backend;
    vk_command_buffer* cmd;
};

}  // namespace lumi
