#pragma once

#include <vector>

#include <entt/entity/registry.hpp>

#include "core/handles.hpp"
#include "core/math.hpp"
#include "sim/components.hpp"

namespace lumi {

// Horizontal extent of the playfield: entities are kept inside it and the
// camera frames it. Vertical bounds come from solid colliders, not from here.
struct world_bounds {
    float min_x = 0.0f;
    float max_x = 0.0f;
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

    // Scratch for collision_system: this step's static solids. Kept here
    // rather than allocated per step; it only grows when the level gains
    // solids.
    std::vector<transform> solid_scratch{};
};

// Spawns a fully-specified box: position/size in world units, its colour, and
// whether it blocks movement.
entt::entity spawn_box(world& w, const float3& position, const float3& size,
                       const float4& color, bool solid = true);

// Spawns the player: a box with movement, collision and a camera target, so
// the control/gravity/integrate/collision systems all pick it up.
entt::entity spawn_player(world& w, const float3& position, const float3& size,
                          const float4& color);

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
