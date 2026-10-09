#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include <entt/entity/registry.hpp>

#include "core/handles.hpp"
#include "core/math.hpp"
#include "sim/components.hpp"
#include "sim/prefab.hpp"

namespace lumi {

// Horizontal extent of the playfield: entities are kept inside it and the
// camera frames it. Vertical bounds come from solid colliders, not from here.
struct world_bounds {
    float min_x = 0.0f;
    float max_x = 0.0f;
};

// Light that reaches everything, from no particular light. Hemisphere
// ambient: `sky` arrives from straight above and `ground` from straight
// below, blended by each surface's normal.
// Most entities one step may queue for destruction; see queue_destroy.
inline constexpr uint32_t MAX_PENDING_DESTROYS = 256;

struct ambient_light {
    float3 sky{0.72f, 0.74f, 0.8f};
    float3 ground{0.26f, 0.24f, 0.22f};
};

// The entity store plus the level-wide data every system needs. `registry` is
// the EnTT world: create entities with registry.create(), attach components
// with registry.emplace<T>(), and walk them with registry.view<Ts...>().
//
// Gameplay lives in sim/systems.cpp as free functions over this; the renderer
// never sees it, and only extract_render_list() reads it to produce a
// render_list.
struct world {
    entt::registry registry{};
    world_bounds   bounds{};
    ambient_light  ambient{};

    // Entity types the level and systems spawn from; see spawn_prefab.
    prefab_library prefabs{};

    // Scratch for collision_system: this step's static solids. Kept here
    // rather than allocated per step; it only grows when the level gains
    // solids.
    std::vector<transform> solid_scratch{};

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
