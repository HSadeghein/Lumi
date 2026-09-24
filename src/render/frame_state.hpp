#pragma once

#include <cstdint>

#include <SDL3/SDL.h>

#include "render/render_resources.hpp"
#include "render/sdl_backend.hpp"
#include "render/upload_arena.hpp"
#include "shared/object_constants.h"
#include "shared/sprite_constants.h"

namespace lumi {

// How much the scene may draw in one frame. Sized by the caller from what it
// actually expects to draw rather than a constant baked into the renderer.
struct frame_config {
    // Indirect draws per frame: one per mesh primitive, one per box. Bounds the
    // object-constants and indirect-command buffers and the draw-id buffer the
    // mesh pipeline indexes them with.
    uint32_t max_draws = 128;
    // Sprite quads per frame, all textures together. Bounds the sprite
    // instance buffer.
    uint32_t max_sprites = 256;
};

// The GPU buffers rebuilt every frame, plus the one upload arena they are
// staged through. Owned by gpu_render_state.
struct frame_state {
    upload_arena   uploads;
    SDL_GPUBuffer* object_buffer   = nullptr;  // object_constants[max_draws]
    SDL_GPUBuffer* indirect_buffer = nullptr;  // indirect commands[max_draws]
    SDL_GPUBuffer* sprite_buffer   = nullptr;  // sprite_instance[max_sprites]
    uint32_t       max_draws       = 0;
    uint32_t       max_sprites     = 0;
};

// This frame's indirect draws, written straight into the mapped upload arena.
// Command N always has first_instance N and its constants at constants[N],
// which is what DrawID == N reads in the vertex shader; draw_list_push is the
// only thing that appends, so the two can never drift apart.
struct draw_list {
    upload_span<SDL_GPUIndexedIndirectDrawCommand> commands;
    upload_span<object_constants>                  constants;
    uint32_t                                       count = 0;
};

// This frame's sprite quads, written straight into the mapped upload arena in
// the order they will be drawn.
struct sprite_list {
    upload_span<sprite_instance> instances;
    uint32_t                     count = 0;
};

// Creates the buffers for `config`. Returns false if any allocation failed,
// having released whatever it did manage to create.
[[nodiscard]] bool frame_state_init(sdl_backend& backend, frame_state& frame,
                                    const frame_config& config);

// Releases every buffer and nulls the handles.
void frame_state_shutdown(sdl_backend& backend, frame_state& frame);

// Maps the upload arena and hands out an empty draw list sized to max_draws,
// and an empty sprite list sized to max_sprites. Pair with frame_state_upload,
// then upload_arena_flush in the copy pass.
draw_list frame_state_begin(sdl_backend& backend, frame_state& frame,
                            sprite_list& sprites);

// Records the copies that move `draws` into the object and indirect buffers,
// and `sprites` into the sprite buffer.
void frame_state_upload(frame_state& frame, const draw_list& draws,
                        const sprite_list& sprites);

// Draws still free in `draws`.
inline uint32_t draw_list_remaining(const draw_list& draws)
{
    return draws.commands.capacity - draws.count;
}

// Appends one draw of `primitive` from `mesh` with `constants`. Returns false,
// appending nothing, when the list is full.
bool draw_list_push(draw_list& draws, const gpu_mesh& mesh,
                    const mesh_primitive&   primitive,
                    const object_constants& constants);

// Appends one sprite. Returns false, appending nothing, when the list is full.
bool sprite_list_push(sprite_list& sprites, const sprite_instance& instance);

}  // namespace lumi
