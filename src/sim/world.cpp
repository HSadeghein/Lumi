#include "sim/world.hpp"

namespace lumi {

bool queue_destroy(world& w, entt::entity entity)
{
    if (w.pending_destroy_count >= MAX_PENDING_DESTROYS)
        return false;
    w.pending_destroy[w.pending_destroy_count++] = entity;
    return true;
}

void clear_particle_spawns(world& w)
{
    w.particle_spawn_count   = 0;
    w.particle_spawn_dropped = 0;
    w.particle_steps         = 0;
    w.particle_seconds       = 0.0f;
}

bool queue_smoke_impulse(world& w, const smoke_impulse& impulse)
{
    if (w.smoke_impulse_count >= MAX_SMOKE_IMPULSES)
        return false;
    w.smoke_impulses[w.smoke_impulse_count++] = impulse;

    if (impulse.type == smoke_impulse_type::shot && impulse.lifetime > 0.0f) {
        // Full: the oldest tunnel, which is the most closed, makes way.
        if (w.smoke_carve_count >= MAX_SMOKE_CARVES) {
            for (uint32_t i = 1; i < w.smoke_carve_count; ++i)
                w.smoke_carves[i - 1] = w.smoke_carves[i];
            --w.smoke_carve_count;
        }
        w.smoke_carves[w.smoke_carve_count++] = {
            impulse.from, impulse.to, impulse.radius, 0.0f, impulse.lifetime};
    }
    return true;
}

void clear_smoke_impulses(world& w)
{
    w.smoke_impulse_count = 0;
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

prefab make_box_prefab(const float3& size, const float4& color, bool solid,
                       surface_material material)
{
    prefab p{};
    prefab_set<transform>(p).size = size;
    prefab_set<previous_transform>(p);
    prefab_set<box_sprite>(p) = box_sprite{color, material};
    if (solid)
        prefab_set<collider>(p) = collider{true};
    return p;
}

prefab make_player_prefab(const float3& size, const float4& color)
{
    prefab p{};
    prefab_set<transform>(p).size = size;
    prefab_set<previous_transform>(p);
    prefab_set<velocity>(p);
    prefab_set<collider>(p) = collider{true};
    prefab_set<kinematic>(p);
    prefab_set<player_tag>(p);
    prefab_set<player_movement>(p);
    prefab_set<box_sprite>(p).color = color;
    // Wades through smoke with a crisp silhouette, and stays visible in it:
    // a side-scroller's hero must not vanish in a smoke screen.
    smoke_interaction& smoke = prefab_set<smoke_interaction>(p);
    smoke.carve_padding      = 4.0f;
    smoke.reveal             = true;
    return p;
}

prefab make_light_prefab(const light& light)
{
    prefab p{};
    // Zero size, so the light sits exactly at the spawn position. No
    // previous_transform: a light nothing moves has nothing to interpolate.
    prefab_set<transform>(p).size = {0.0f, 0.0f, 0.0f};
    prefab_set<lumi::light>(p)    = light;
    return p;
}

prefab make_particle_emitter_prefab(particle_effect_handle effect)
{
    prefab p{};
    prefab_set<transform>(p).size = {0.0f, 0.0f, 0.0f};
    prefab_set<previous_transform>(p);
    prefab_set<particle_emitter>(p).effect = effect;
    return p;
}

entt::entity spawn_particle_emitter(world& w, const float3& position,
                                    particle_effect_handle effect)
{
    return spawn_prefab(w, make_particle_emitter_prefab(effect), position);
}

entt::entity spawn_box(world& w, const float3& position, const float3& size,
                       const float4& color, bool solid,
                       surface_material material)
{
    return spawn_prefab(w, make_box_prefab(size, color, solid, material),
                        position);
}

entt::entity spawn_player(world& w, const float3& position, const float3& size,
                          const float4& color)
{
    return spawn_prefab(w, make_player_prefab(size, color), position);
}

entt::entity spawn_light(world& w, const float3& position, const light& light)
{
    return spawn_prefab(w, make_light_prefab(light), position);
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
