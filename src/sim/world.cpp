#include "sim/world.hpp"

namespace lumi {

bool queue_destroy(world& w, entt::entity entity)
{
    if (w.pending_destroy_count >= MAX_PENDING_DESTROYS)
        return false;
    w.pending_destroy[w.pending_destroy_count++] = entity;
    return true;
}

void flush_destroy_queue(world& w)
{
    for (uint32_t i = 0; i < w.pending_destroy_count; ++i) {
        // The same entity may have been queued twice, or destroyed some other
        // way since; destroying it again would be an error in EnTT.
        if (w.registry.valid(w.pending_destroy[i]))
            w.registry.destroy(w.pending_destroy[i]);
    }
    w.pending_destroy_count = 0;
}

entt::entity spawn_box(world& w, const float3& position, const float3& size,
                       const float4& color, bool solid,
                       surface_material material)
{
    const entt::entity entity = w.registry.create();
    w.registry.emplace<transform>(entity, transform{position, size});
    w.registry.emplace<previous_transform>(entity,
                                           previous_transform{position});
    w.registry.emplace<box_sprite>(entity, box_sprite{color, material});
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

entt::entity spawn_light(world& w, const float3& position, const light& light)
{
    const entt::entity entity = w.registry.create();
    // No previous_transform: a light nothing moves has nothing to interpolate.
    w.registry.emplace<transform>(entity,
                                  transform{position, {0.0f, 0.0f, 0.0f}});
    w.registry.emplace<lumi::light>(entity, light);
    return entity;
}

void set_light(world& w, entt::entity entity, const light& light)
{
    w.registry.emplace_or_replace<lumi::light>(entity, light);
}

void remove_light(world& w, entt::entity entity)
{
    if (!w.registry.valid(entity))
        return;
    w.registry.remove<light>(entity);

    // Counted across every component pool rather than checked against a list
    // of known components, so it stays right as components are added.
    size_t remaining = 0;
    for (auto [id, storage] : w.registry.storage())
        if (storage.contains(entity))
            ++remaining;

    if (remaining == 1 && w.registry.all_of<transform>(entity))
        w.registry.destroy(entity);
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
