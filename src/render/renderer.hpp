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

// Name the player mesh is registered under in `assets`; app_init loads the
// glTF file into this slot. When it is missing the player falls back to the
// procedural box, so the game still runs without its art.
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
