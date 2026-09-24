#include "sim/world.hpp"

namespace lumi {

entt::entity spawn_box(world& w, const float3& position, const float3& size,
                       const float4& color, bool solid)
{
    const entt::entity entity = w.registry.create();
    w.registry.emplace<transform>(entity, transform{position, size});
    w.registry.emplace<previous_transform>(entity,
                                           previous_transform{position});
    w.registry.emplace<box_sprite>(entity, box_sprite{color});
    if (solid)
        w.registry.emplace<collider>(entity, collider{true});
    return entity;
}

entt::entity spawn_player(world& w, const float3& position, const float3& size,
                          const float4& color)
{
    const entt::entity entity = w.registry.create();

    w.registry.emplace<transform>(entity, transform{position, size});
    w.registry.emplace<previous_transform>(entity,
                                           previous_transform{position});
    w.registry.emplace<velocity>(entity, velocity{});
    w.registry.emplace<collider>(entity, collider{true});
    w.registry.emplace<kinematic>(entity, kinematic{});
    w.registry.emplace<player_tag>(entity);
    w.registry.emplace<player_movement>(entity, player_movement{});
    w.registry.emplace<box_sprite>(entity, box_sprite{color});

    return entity;
}

void set_mesh_sprite(world& w, entt::entity entity, mesh_handle mesh)
{
    // box_sprite is deliberately kept. mesh_sprite takes precedence, so the
    // extraction pass still emits only one draw, but the box colour rides along
    // as the mesh draw's fallback for when the renderer cannot draw the mesh.
    w.registry.emplace_or_replace<mesh_sprite>(entity, mesh_sprite{mesh});
}

void set_sprite(world& w, entt::entity entity, const sprite& sprite)
{
    // Like set_mesh_sprite, box_sprite stays as the fallback colour.
    w.registry.emplace_or_replace<lumi::sprite>(entity, sprite);
}

void set_player_animations(world& w, entt::entity entity,
                           const player_animation_set& set)
{
    w.registry.emplace_or_replace<player_animation_set>(entity, set);
    w.registry.emplace_or_replace<sprite_animation>(entity,
                                                    sprite_animation{set.idle});
}

}  // namespace lumi
