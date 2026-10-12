#pragma once

#include <cstdint>
#include <optional>
#include <utility>

#include <SDL3/SDL.h>

#include "core/shadow_cascades.hpp"
#include "render/gpu_resource.hpp"
#include "render/render_resources.hpp"
#include "render/upload_arena.hpp"
#include "render/vulkan_backend.hpp"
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

    // ---- GPU particles (render/particle_system.hpp) ----
    // Particles alive at once, all effects together: the pool every GPU
    // particle buffer is sized by. Rounded up to whole scan blocks (1024);
    // at most 1M.
    uint32_t max_particles = 262144;
    // Spawn batches per frame: one per emitter per simulation step.
    uint32_t max_particle_spawns = 1024;
    // Force fields per frame.
    uint32_t max_force_fields = 32;
    // Alpha particles sorted and drawn per frame. A power of two of at
    // least 1024; alpha particles past it are not drawn.
    uint32_t particle_sort_capacity = 16384;
    // Cells of the particle light volume along x, y and z. The volume
    // follows the camera; its cell size is a live setting.
    uint32_t particle_light_cells_x = 64;
    uint32_t particle_light_cells_y = 48;
    uint32_t particle_light_cells_z = 8;

    // ---- Volumetric smoke (render/smoke_system.hpp) ----
    // Cells of the smoke grid, each count rounded up to a whole number of
    // 8-cell bricks. The grid follows the camera; its cell size is a live
    // setting. Along x it follows the window too: the view's width (one
    // world unit per pixel) plus `smoke_margin_x` units past each side, so
    // smoke just off screen survives a short pan - at most
    // `max_smoke_cells_x`. y and z are fixed: 112 x 32 cells of 10 units
    // cover a 1080p view's height and the lanes' depth. A 1080p window
    // gives 248 cells across, about 65 MB.
    float    smoke_margin_x    = 256.0f;
    uint32_t max_smoke_cells_x = 384;
    uint32_t smoke_cells_y     = 112;
    uint32_t smoke_cells_z     = 32;
    // Blasts and shots per frame, and carves (open shot tunnels plus
    // carving movers) drawn per frame.
    uint32_t max_smoke_impulses = 32;
    uint32_t max_smoke_carves   = 64;
};

// This frame's indirect draws, written straight into the mapped upload arena.
// Command N always has first_instance N and its constants at constants[N],
// which is what DrawID == N reads in the vertex shader; draw_list_push is the
// only thing that appends, so the two can never drift apart.
struct draw_list {
    upload_span<gpu_indexed_indirect_command> commands;
    upload_span<object_constants>             constants;
    uint32_t                                  count = 0;
};

// This frame's sprite quads, written straight into the mapped upload arena in
// the order they will be drawn.
struct sprite_list {
    upload_span<sprite_instance> instances;
    uint32_t                     count = 0;
};

// This frame's shadow-pass draws: for each cascade, a run of copies of the
// frame's draw commands, keeping only the casters that can reach that
// cascade. A copy keeps its first_instance, so it still reads its draw's
// object constants - the shadow pass needs no constants of its own.
struct shadow_draw_list {
    upload_span<gpu_indexed_indirect_command> commands;
    uint32_t                                  count = 0;
    // Cascade c draws commands[first[c]] .. commands[first[c] + size[c] - 1].
    uint32_t first[MAX_SHADOW_CASCADES]{};
    uint32_t size[MAX_SHADOW_CASCADES]{};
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
        vulkan_backend& backend, const frame_config& config);

    // Maps the upload arena and hands out an empty draw list sized to
    // max_draws, an empty sprite list sized to max_sprites, an empty light
    // list sized to max_lights and an empty shadow draw list sized to
    // max_draws per cascade. Pair with upload(), then flush() in the copy
    // pass.
    draw_list begin(vulkan_backend& backend, sprite_list& sprites,
                    light_list& lights, shadow_draw_list& shadow_draws);

    // Records the copies that move `draws` into the object and indirect
    // buffers, `sprites` into the sprite buffer, `lights` into the light
    // buffer and `shadow_draws` into the shadow indirect buffer.
    void upload(const draw_list& draws, const sprite_list& sprites,
                const light_list& lights, const shadow_draw_list& shadow_draws);

    // Replays the recorded copies into `pass`; see upload_arena::flush.
    void flush(vulkan_backend& backend, vk_copy_pass* pass)
    {
        m_uploads.flush(backend, pass);
    }

    vk_buffer* object_buffer() const { return m_object_buffer.get(); }
    vk_buffer* indirect_buffer() const { return m_indirect_buffer.get(); }
    vk_buffer* sprite_buffer() const { return m_sprite_buffer.get(); }
    vk_buffer* light_buffer() const { return m_light_buffer.get(); }
    vk_buffer* shadow_indirect_buffer() const
    {
        return m_shadow_indirect_buffer.get();
    }
    uint32_t max_draws() const { return m_max_draws; }
    uint32_t max_sprites() const { return m_max_sprites; }
    uint32_t max_lights() const { return m_max_lights; }

   private:
    explicit frame_state(upload_arena&& uploads) : m_uploads(std::move(uploads))
    {}

    upload_arena m_uploads;
    gpu_buffer   m_object_buffer;    // object_constants[max_draws]
    gpu_buffer   m_indirect_buffer;  // indirect commands[max_draws]
    gpu_buffer   m_sprite_buffer;    // sprite_instance[max_sprites]
    gpu_buffer   m_light_buffer;     // gpu_light[max_lights]
    // indirect commands[max_draws * MAX_SHADOW_CASCADES]
    gpu_buffer m_shadow_indirect_buffer;
    uint32_t   m_max_draws   = 0;
    uint32_t   m_max_sprites = 0;
    uint32_t   m_max_lights  = 0;
};

// Draws still free in `draws`.
inline uint32_t draw_list_remaining(const draw_list& draws)
{
    return draws.commands.capacity - draws.count;
}

// The indirect command that draws `primitive` of `mesh` as draw `draw_id`.
gpu_indexed_indirect_command make_draw_command(const gpu_mesh&       mesh,
                                               const mesh_primitive& primitive,
                                               uint32_t              draw_id);

// Appends one draw of `primitive` from `mesh` with `constants`. Returns false,
// appending nothing, when the list is full.
bool draw_list_push(draw_list& draws, const gpu_mesh& mesh,
                    const mesh_primitive&   primitive,
                    const object_constants& constants);

// Appends one sprite. Returns false, appending nothing, when the list is full.
bool sprite_list_push(sprite_list& sprites, const sprite_instance& instance);

// Appends one light. Returns false, appending nothing, when the list is full.
bool light_list_push(light_list& lights, const gpu_light& light);

// Appends a copy of `command` to the shadow draws. Returns false, appending
// nothing, when the list is full. Cascades are filled one after another; the
// caller records each one's first/size around its pushes.
bool shadow_draw_list_push(shadow_draw_list&                   draws,
                           const gpu_indexed_indirect_command& command);

}  // namespace lumi
