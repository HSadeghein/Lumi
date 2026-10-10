#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include <entt/entity/registry.hpp>

#include "core/handles.hpp"
#include "core/math.hpp"
#include "core/smoke_impulse.hpp"
#include "sim/components.hpp"
#include "sim/prefab.hpp"

namespace lumi {

// Horizontal extent of the playfield: entities are kept inside it and the
// camera frames it. Vertical bounds come from solid colliders, not from here.
struct world_bounds {
    float min_x = 0.0f;
    float max_x = 0.0f;
};

// Most entities one step may queue for destruction; see queue_destroy.
inline constexpr uint32_t MAX_PENDING_DESTROYS = 256;

// Most particle spawn batches one frame may queue (one per emitter per
// step); see world::particle_spawns.
inline constexpr uint32_t MAX_PARTICLE_SPAWN_BATCHES = 512;

// Particles one emitter spawned over one simulation step, queued for the
// renderer. `from`/`to` are the emitter's position at the step's start and
// end; `step` counts the frame's steps from 0.
struct particle_spawn_batch {
    particle_effect_handle effect{};
    float3                 from{};
    float3                 to{};
    uint32_t               count        = 0;
    uint32_t               seed         = 0;
    uint32_t               serial       = 0;
    uint32_t               step         = 0;
    float                  step_seconds = 0.0f;
};

// Most volumetric-smoke impulses one frame may queue, and most shot tunnels
// open at once; see queue_smoke_impulse.
inline constexpr uint32_t MAX_SMOKE_IMPULSES = 32;
inline constexpr uint32_t MAX_SMOKE_CARVES   = 64;

// A one-off disturbance of the volumetric smoke (docs/volumetric_smoke.md,
// section 9), queued by gameplay with queue_smoke_impulse.
struct smoke_impulse {
    smoke_impulse_type type = smoke_impulse_type::blast;
    // The blast's centre, or the shot's start and end.
    float3 from{};
    float3 to{};
    // Blast: how far it reaches. Shot: the tunnel's radius.
    float radius = 60.0f;
    // Push, units per second at the centre or along the line.
    float strength = 600.0f;
    // Blast: share of the density cleared at the centre, 0..1.
    float clear = 1.0f;
    // Shot: seconds the tunnel takes to close.
    float lifetime = 1.0f;
};

// An open shot tunnel through the smoke, aged by smoke_carve_system and
// drawn shrinking until `age` reaches `lifetime`.
struct smoke_carve {
    float3 from{};
    float3 to{};
    float  radius   = 8.0f;
    float  age      = 0.0f;
    float  lifetime = 1.0f;
};

// Light that reaches everything, from no particular light. Hemisphere
// ambient: `sky` arrives from straight above and `ground` from straight
// below, blended by each surface's normal. sRGB as picked.
struct ambient_light {
    float3 sky{0.72f, 0.74f, 0.8f};
    float3 ground{0.26f, 0.24f, 0.22f};
};

// The sun: one directional light over the whole level, and the only light
// that casts shadows. Aimed by two angles, the way a person places a sun;
// extraction turns them into a direction (see sun_direction).
struct sun_light {
    // sRGB as picked, scaled by intensity.
    float3 color{1.0f, 0.86f, 0.68f};
    float  intensity = 1.6f;
    // Compass bearing the sun stands at, in degrees around +y: 0 is in front
    // of the play plane (+z, the camera's side), 90 to its right (+x).
    float azimuth_degrees = 50.0f;
    // Height above the horizon in degrees; 90 is straight overhead.
    float elevation_degrees = 40.0f;
    bool  cast_shadows      = true;
};

// The sky, drawn wherever no geometry is: a gradient from the horizon up to
// the zenith, the ground colour below the horizon, and the sun's disk and
// glow on top. sRGB as picked.
struct sky_colors {
    float3 zenith{0.24f, 0.36f, 0.62f};
    float3 horizon{0.86f, 0.70f, 0.56f};
    float3 ground{0.16f, 0.15f, 0.16f};
};

// Level-wide lighting that belongs to no entity.
struct world_environment {
    ambient_light ambient{};
    sun_light     sun{};
    sky_colors    sky{};
};

// The entity store plus the level-wide data every system needs. `registry` is
// the EnTT world: create entities with registry.create(), attach components
// with registry.emplace<T>(), and walk them with registry.view<Ts...>().
//
// Gameplay lives in sim/systems.cpp as free functions over this; the renderer
// never sees it, and only extract_render_list() reads it to produce a
// render_list.
struct world {
    entt::registry    registry{};
    world_bounds      bounds{};
    world_environment environment{};

    // Entity types the level and systems spawn from; see spawn_prefab.
    prefab_library prefabs{};

    // Scratch for collision_system: this step's static solids. Kept here
    // rather than allocated per step; it only grows when the level gains
    // solids.
    std::vector<transform> solid_scratch{};

    // The part of every particle effect the simulation runs - when and how
    // many to spawn - indexed by effect handle. Copied in from the asset
    // store by the app whenever effects load or change; sim cannot see
    // assets, and does not need the rest of an effect.
    std::array<particle_emission, MAX_PARTICLE_EFFECTS> particle_emissions{};

    // This frame's particle spawns, appended by particle_emitter_system each
    // step, read by extract_particles and emptied by clear_particle_spawns
    // once per frame. Fixed-size, so queuing never allocates; batches past
    // the end are dropped (and counted).
    std::array<particle_spawn_batch, MAX_PARTICLE_SPAWN_BATCHES>
             particle_spawns{};
    uint32_t particle_spawn_count   = 0;
    uint32_t particle_spawn_dropped = 0;
    // Steps and seconds simulated since the last clear, and the particle
    // clock (wrapped to keep float precision), for the GPU particles.
    uint32_t particle_steps   = 0;
    float    particle_seconds = 0.0f;
    float    particle_time    = 0.0f;

    // This frame's volumetric smoke impulses, queued by queue_smoke_impulse,
    // read by extract_smoke and emptied by clear_smoke_impulses once per
    // frame; and the shot tunnels still open, aged every step. Fixed-size:
    // queuing never allocates, and impulses past the end are dropped.
    std::array<smoke_impulse, MAX_SMOKE_IMPULSES> smoke_impulses{};
    uint32_t                                      smoke_impulse_count = 0;
    std::array<smoke_carve, MAX_SMOKE_CARVES>     smoke_carves{};
    uint32_t                                      smoke_carve_count = 0;

    // Entities to destroy at the end of the current step. Filled by
    // queue_destroy, emptied by flush_destroy_queue; fixed-size so queuing
    // never allocates.
    std::array<entt::entity, MAX_PENDING_DESTROYS> pending_destroy{};
    uint32_t                                       pending_destroy_count = 0;
};

// Marks `entity` for destruction once the current step's systems have all
// run. Systems use this instead of registry.destroy(), which would invalidate
// any view still iterating. Returns false, queuing nothing, when the queue is
// full; raise MAX_PENDING_DESTROYS if that ever happens.
bool queue_destroy(world& w, entt::entity entity);

// Empties this frame's particle spawns once extract_particles has handed
// them to the render list. The app calls it once per frame.
void clear_particle_spawns(world& w);

// Queues a disturbance of the volumetric smoke for this frame; a shot also
// opens a tunnel that closes over its lifetime (the oldest open one makes
// way when MAX_SMOKE_CARVES are open). Returns false, queuing nothing, when
// MAX_SMOKE_IMPULSES are already queued this frame.
bool queue_smoke_impulse(world& w, const smoke_impulse& impulse);

// Empties this frame's smoke impulses once extract_smoke has handed them to
// the render list. The app calls it once per frame.
void clear_smoke_impulses(world& w);

// Destroys everything queue_destroy collected. simulate() calls this once at
// the end of every step; nothing else should need to.
void flush_destroy_queue(world& w);

// Prefabs for the engine's basic entity kinds, to register in a
// prefab_library or spawn directly. The spawn_* helpers below are these plus
// spawn_prefab.
//   box:    a drawn box; `solid` adds a collider that blocks movement.
//   player: a box with movement, collision and a camera target.
//   light:  a zero-size transform carrying `light`.
prefab make_box_prefab(const float3& size, const float4& color,
                       bool             solid    = true,
                       surface_material material = surface_material::lit);
prefab make_player_prefab(const float3& size, const float4& color);
prefab make_light_prefab(const light& light);
//   particle emitter: a zero-size transform carrying a particle_emitter of
//   `effect`, with a previous_transform so a moved emitter trails smoothly.
prefab make_particle_emitter_prefab(particle_effect_handle effect);

// Spawns a fully-specified box: position/size in world units, its colour,
// whether it blocks movement, and how its surface is drawn.
entt::entity spawn_box(world& w, const float3& position, const float3& size,
                       const float4& color, bool solid = true,
                       surface_material material = surface_material::lit);

// Spawns the player: a box with movement, collision and a camera target, so
// the control/gravity/integrate/collision systems all pick it up.
entt::entity spawn_player(world& w, const float3& position, const float3& size,
                          const float4& color);

// Spawns a standalone light at `position`: an entity with a zero-size
// transform, so the light sits exactly there (plus the light's own offset).
entt::entity spawn_light(world& w, const float3& position, const light& light);

// Spawns a standalone particle emitter of `effect` at `position`.
entt::entity spawn_particle_emitter(world& w, const float3& position,
                                    particle_effect_handle effect);

// Makes an existing entity a light source as well, carried along wherever it
// moves; see the light component for where on it the light sits.
void set_light(world& w, entt::entity entity, const light& light);

// Takes the light off `entity`. An entity left with nothing but its
// transform - one spawn_light made - is destroyed along with it; anything
// else keeps living without its light.
void remove_light(world& w, entt::entity entity);

// Draws an entity as an uploaded mesh instead of its procedural box. The box
// stays on the entity as the fallback when the mesh cannot be drawn.
void set_mesh_sprite(world& w, entt::entity entity, mesh_handle mesh);

// Draws an entity as a sprite instead of its mesh or procedural box. The box
// stays on the entity as the fallback when the sprite cannot be drawn.
void set_sprite(world& w, entt::entity entity, const sprite& sprite);

// Animates an entity's sprite from its movement, starting on `set.idle`. The
// entity needs a sprite, velocity and kinematic, as the player has.
void set_player_animations(world& w, entt::entity entity,
                           const player_animation_set& set);

}  // namespace lumi
