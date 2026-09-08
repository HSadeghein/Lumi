#pragma once

#include <SDL3/SDL.h>

#include <cstdint>
#include <vector>

#include "assets/assets.hpp"
#include "core/math.hpp"
#include "game/game.hpp"
#include "input/input.hpp"
#include "render/camera.hpp"
#include "render/render_resources.hpp"
#include "render/sdl_backend.hpp"

namespace lumi {

struct draw_cmd {           // 32 bytes, self-contained
    uint64_t sort_key;      // [layer:8][lane:8][texture_id:16][depth:32]
    float3   pos;
    float2   size;
    uint16_t texture_id;
    uint16_t frame_id;      // atlas sub-rect
    uint32_t tint;          // RGBA8
};

struct render_list {
    std::vector<draw_cmd> cmds;
    camera                camera;
};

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

// GPU resources needed to draw the game world; owned by app_state, created
// once via renderer_init and destroyed via renderer_shutdown.
struct gpu_render_state {
    SDL_GPUGraphicsPipeline* pipeline        = nullptr;
    // Second pipeline for loaded meshes: same targets and depth state as the
    // box pipeline, but the mesh_vertex layout and a lit shader instead of the
    // box shader's flat per-face colors.
    SDL_GPUGraphicsPipeline* mesh_pipeline   = nullptr;
    SDL_GPUBuffer*           vertex_buffer   = nullptr;
    SDL_GPUTransferBuffer*   transfer_buffer = nullptr;
    // Per-draw object constants (model/normal_scale/base_color), one entry
    // per indirect draw command, read by the mesh vertex shader as a storage
    // buffer indexed by DrawID.
    SDL_GPUBuffer*           object_storage_buffer          = nullptr;
    SDL_GPUTransferBuffer*   object_storage_transfer_buffer = nullptr;
    // SDL_GPUIndexedIndirectDrawCommand entries consumed by one
    // draw_indexed_primitives_indirect call per frame.
    SDL_GPUBuffer*           indirect_buffer          = nullptr;
    SDL_GPUTransferBuffer*   indirect_transfer_buffer = nullptr;
    // Sequential draw ids (0..MAX_INDIRECT_DRAWS-1), bound as an
    // instance-rate vertex buffer so the vertex shader can index
    // object_storage_buffer per draw. Filled once at init, never re-uploaded.
    SDL_GPUBuffer*           draw_id_buffer = nullptr;
    // Depth buffer for the 3D world; (re)created to match the window size.
    SDL_GPUTexture*          depth_texture        = nullptr;
    Uint32                   depth_texture_width  = 0;
    Uint32                   depth_texture_height = 0;
    camera                   camera{};
    // Compiled stages behind the two pipelines above, kept so a reload can
    // recompile just the file that changed.
    pipeline_shaders         box_shaders{};
    pipeline_shaders         mesh_shaders{};
    // Newest write time across the shared CPU/GPU headers. Every shader can
    // #include them, so a change there makes all stages stale at once.
    int64_t                  shared_header_stamp = 0;
    // Set once by app_init after assets::load_mesh succeeds; INVALID_HANDLE
    // when the player mesh failed to load, in which case the player draws as
    // a box instead.
    mesh_handle              player_mesh_handle = INVALID_HANDLE;
};

// Compiles the built-in shape shaders and builds the graphics pipeline used
// to draw the floor/player as colored 3D boxes. Returns false on failure.
[[nodiscard]] bool renderer_init(sdl_backend& backend, gpu_render_state& state);

// Releases the pipeline/buffers created by renderer_init.
void renderer_shutdown(sdl_backend& backend, gpu_render_state& state);

// Recompiles the shaders of every pipeline whose source files changed since
// they were last compiled, and swaps in the rebuilt pipeline. A pipeline whose
// shaders fail to compile keeps the one it already had, so a typo mid-edit
// shows up in the log rather than as a black screen. Returns true if any
// pipeline was replaced.
bool renderer_reload_shaders(sdl_backend& backend, gpu_render_state& state);

// Name app_init passes to assets::load_mesh for the player's glTF file, and
// the resulting handle is stored in gpu_render_state::player_mesh_handle —
// this name is never looked up again afterward. When the load fails the
// player falls back to the procedural box, so the game still runs without
// its art.
inline constexpr const char* kPlayerMeshName = "player";

// Renders one frame: builds the floor box in world space, uploads it to the
// GPU, draws the player as the loaded mesh (or a box if none loaded), and
// presents through the fixed-angle orthographic camera that follows the
// player, or the free-fly camera while it is toggled on (see camera::free_mode).
// delta_seconds is real elapsed time, used only to move the free camera.
void renderer_draw_game(sdl_backend& backend, gpu_render_state& state,
                        render_resources& resources, assets& asset_store,
                        const game_state& game, const input_state& input,
                        float delta_seconds);

}  // namespace lumi
