#pragma once

#include <SDL3/SDL.h>

#include <cstdint>
#include <vector>

#include "assets/assets.hpp"
#include "core/math.hpp"
#include "input/input.hpp"
#include "render/camera.hpp"
#include "render/frame_state.hpp"
#include "render/render_list.hpp"
#include "render/render_resources.hpp"
#include "render/sdl_backend.hpp"

namespace lumi {

// One pipeline's compiled shader stages, kept alive between reloads so that
// editing a single .hlsl recompiles only that file and reuses the other stage
// as it is. The stamps are the write times the stages were compiled from, as a
// count of clock ticks; 0 means "never compiled". Released by renderer_shutdown.
struct pipeline_shaders {
    SDL_GPUShader* vertex         = nullptr;
    SDL_GPUShader* fragment       = nullptr;
    int64_t        vertex_stamp   = 0;
    int64_t        fragment_stamp = 0;
};

// A run of consecutive sprites sharing one texture, drawn as a single
// instanced draw starting at `first` in the frame's sprite buffer.
struct sprite_run {
    SDL_GPUTexture* texture = nullptr;
    uint32_t        first   = 0;
    uint32_t        count   = 0;
};

// GPU resources needed to draw the game world; owned by app_state, created
// once via renderer_init and destroyed via renderer_shutdown.
struct gpu_render_state {
    // The one scene pipeline. Loaded meshes and procedural boxes (the unit cube
    // in render_resources, scaled per draw) both go through it, batched into a
    // single indirect multi-draw per frame.
    SDL_GPUGraphicsPipeline* mesh_pipeline = nullptr;
    // Sequential draw ids (0..max_draws-1), bound as an instance-rate vertex
    // buffer so the vertex shader can index the object buffer with DrawID.
    // Every draw command's first_instance is its own index, so instance-rate
    // fetch hands each draw its id - SV_InstanceID would not, since on some
    // backends it ignores first_instance. Filled once at init, never changes.
    SDL_GPUBuffer* draw_id_buffer = nullptr;
    // Buffers rebuilt every frame and the upload arena that stages them; see
    // render/frame_state.hpp.
    frame_state frame{};
    // Depth buffer for the 3D world; (re)created to match the window size.
    SDL_GPUTexture* depth_texture        = nullptr;
    Uint32          depth_texture_width  = 0;
    Uint32          depth_texture_height = 0;
    camera          camera{};
    // Compiled stages behind mesh_pipeline, kept so a reload can recompile
    // just the file that changed.
    pipeline_shaders mesh_shaders{};
    // Camera-facing textured quads, drawn after the meshes. No vertex buffer:
    // each quad is expanded in the vertex shader from the frame's sprite
    // buffer. Alpha-tested rather than blended, so sprites need no sorting.
    SDL_GPUGraphicsPipeline* sprite_pipeline = nullptr;
    pipeline_shaders         sprite_shaders{};
    // Nearest-neighbour, clamped: pixel art stays crisp at any scale and a
    // frame never samples its neighbour on the sheet.
    SDL_GPUSampler* sprite_sampler = nullptr;
    // This frame's per-texture sprite draws. Reserved to max_sprites at init,
    // which is also the most runs a frame can produce, so it never
    // reallocates while drawing.
    std::vector<sprite_run> sprite_runs;
    // Newest write time across the shared CPU/GPU headers. Every shader can
    // #include them, so a change there makes all stages stale at once.
    int64_t shared_header_stamp = 0;
};

// Compiles the mesh and sprite shaders, builds their pipelines, and creates
// the draw-id and per-frame GPU buffers sized by `config`. Returns false on failure. What
// actually gets drawn is not decided here: the caller passes a render_list to
// renderer_draw_game every frame.
[[nodiscard]] bool renderer_init(sdl_backend& backend, gpu_render_state& state,
                                 const frame_config& config);

// Releases the pipeline/buffers created by renderer_init.
void renderer_shutdown(sdl_backend& backend, gpu_render_state& state);

// Recompiles the shaders whose source files changed since they were last
// compiled, and swaps in the rebuilt pipeline. Shaders that fail to compile
// keep the pipeline already in place, so a typo mid-edit shows up in the log
// rather than as a black screen. Returns true if the pipeline was replaced.
bool renderer_reload_shaders(sdl_backend& backend, gpu_render_state& state);

// Renders one frame from `list`: uploads the boxes, mesh draws and sprites it
// carries, then draws them through the fixed-angle orthographic camera framed by
// list.focus, or the free-fly camera while it is toggled on (see
// camera::free_mode). delta_seconds is real elapsed time, used only to move
// the free camera.
//
// The renderer never sees the simulation. Everything it draws arrives as pure
// data, so it can be pointed at any scene that produces a render_list.
void renderer_draw_game(sdl_backend& backend, gpu_render_state& state,
                        render_resources& resources, assets& asset_store,
                        const render_list& list, const input_state& input,
                        float delta_seconds);

}  // namespace lumi
