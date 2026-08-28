#pragma once

#include <SDL3/SDL.h>

#include <cstdint>
#include <vector>

#include "core/math.hpp"
#include "game/game.hpp"
#include "render/camera.hpp"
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

// GPU resources needed to draw the game world; owned by app_state, created
// once via renderer_init and destroyed via renderer_shutdown.
struct gpu_render_state {
    SDL_GPUGraphicsPipeline* pipeline        = nullptr;
    SDL_GPUBuffer*           vertex_buffer   = nullptr;
    SDL_GPUTransferBuffer*   transfer_buffer = nullptr;
    // Depth buffer for the 3D world; (re)created to match the window size.
    SDL_GPUTexture*          depth_texture        = nullptr;
    Uint32                   depth_texture_width  = 0;
    Uint32                   depth_texture_height = 0;
    camera                   camera{};
};

// Compiles the built-in shape shaders and builds the graphics pipeline used
// to draw the floor/player as colored 3D boxes. Returns false on failure.
[[nodiscard]] bool renderer_init(sdl_backend& backend, gpu_render_state& state);

// Releases the pipeline/buffers created by renderer_init.
void renderer_shutdown(sdl_backend& backend, gpu_render_state& state);

// Renders one frame: builds the floor/player boxes in world space, uploads
// them to the GPU, and draws them through a fixed-angle orthographic camera
// that follows the player.
void renderer_draw_game(sdl_backend& backend, gpu_render_state& state,
                        const game_state& game);

}  // namespace lumi
