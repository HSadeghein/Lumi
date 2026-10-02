#pragma once

#include <cstdint>
#include <optional>
#include <utility>

#include <SDL3/SDL.h>

#include "render/gpu_resource.hpp"
#include "render/render_resources.hpp"
#include "render/sdl_backend.hpp"
#include "render/upload_arena.hpp"
#include "shared/light_constants.h"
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
    // Lights per frame, all types together. Bounds the light buffer the
    // lighting pass reads; every light is evaluated for every pixel, so this
    // is also a cost ceiling.
    uint32_t max_lights = 64;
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

// This frame's lights, written straight into the mapped upload arena.
struct light_list {
    upload_span<gpu_light> lights;
    uint32_t               count = 0;
};

// The GPU buffers rebuilt every frame, plus the one upload arena they are
// staged through. Owned by the renderer.
//
// RAII: owns the four buffers and the arena. Rule of zero.
class frame_state {
   public:
    // Creates the buffers for `config`. Each capacity is at least one: a
    // zero-sized buffer is rejected by some backends, and an empty scene is a
    // perfectly valid thing to render.
    [[nodiscard]] static std::optional<frame_state> create(
        sdl_backend& backend, const frame_config& config);

    // Maps the upload arena and hands out an empty draw list sized to
    // max_draws, an empty sprite list sized to max_sprites and an empty light
    // list sized to max_lights. Pair with upload(), then flush() in the copy
    // pass.
    draw_list begin(sdl_backend& backend, sprite_list& sprites,
                    light_list& lights);

    // Records the copies that move `draws` into the object and indirect
    // buffers, `sprites` into the sprite buffer and `lights` into the light
    // buffer.
    void upload(const draw_list& draws, const sprite_list& sprites,
                const light_list& lights);

    // Replays the recorded copies into `pass`; see upload_arena::flush.
    void flush(sdl_backend& backend, SDL_GPUCopyPass* pass)
    {
        m_uploads.flush(backend, pass);
    }

    SDL_GPUBuffer* object_buffer() const { return m_object_buffer.get(); }
    SDL_GPUBuffer* indirect_buffer() const { return m_indirect_buffer.get(); }
    SDL_GPUBuffer* sprite_buffer() const { return m_sprite_buffer.get(); }
    SDL_GPUBuffer* light_buffer() const { return m_light_buffer.get(); }
    uint32_t       max_draws() const { return m_max_draws; }
    uint32_t       max_sprites() const { return m_max_sprites; }
    uint32_t       max_lights() const { return m_max_lights; }

   private:
    explicit frame_state(upload_arena&& uploads) : m_uploads(std::move(uploads))
    {}

    upload_arena m_uploads;
    gpu_buffer   m_object_buffer;    // object_constants[max_draws]
    gpu_buffer   m_indirect_buffer;  // indirect commands[max_draws]
    gpu_buffer   m_sprite_buffer;    // sprite_instance[max_sprites]
    gpu_buffer   m_light_buffer;     // gpu_light[max_lights]
    uint32_t     m_max_draws   = 0;
    uint32_t     m_max_sprites = 0;
    uint32_t     m_max_lights  = 0;
};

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

// Appends one light. Returns false, appending nothing, when the list is full.
bool light_list_push(light_list& lights, const gpu_light& light);

}  // namespace lumi
