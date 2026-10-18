#include "sim/prefab.hpp"

#include <cstdio>

#include "sim/world.hpp"

namespace lumi {

namespace {

// Adds one component from a prefab slot. A template so the empty-type branch
// is discarded: EnTT stores tag components (player_tag) without a value.
template <typename T>
void emplace_from_prefab(entt::registry& registry, entt::entity entity,
                         const prefab& p)
{
    if (!prefab_has<T>(p))
        return;
    if constexpr (std::is_empty_v<T>)
        registry.emplace<T>(entity);
    else
        registry.emplace<T>(entity, prefab_slot<T>(p));
}

// Copies one component of `entity`, if it has it, into its slot in `p`.
template <typename T>
void capture_component(const entt::registry& registry, entt::entity entity,
                       prefab& p)
{
    if (!registry.all_of<T>(entity))
        return;
    if constexpr (std::is_empty_v<T>)
        prefab_set<T>(p);
    else
        prefab_set<T>(p) = registry.get<T>(entity);
}

// Gives `entity` component T exactly as `p` has it, or takes it away.
template <typename T>
void apply_component(entt::registry& registry, entt::entity entity,
                     const prefab& p)
{
    if (!prefab_has<T>(p))
        registry.remove<T>(entity);
    else if constexpr (std::is_empty_v<T>) {
        if (!registry.all_of<T>(entity))
            registry.emplace<T>(entity);
    } else
        registry.emplace_or_replace<T>(entity, prefab_slot<T>(p));
}

}  // namespace

std::byte* prefab_slot_bytes(prefab& p, component_id id)
{
    switch (id) {
#define LUMI_SLOT_CASE(T) \
    case component_id::T: \
        return reinterpret_cast<std::byte*>(&p.T##_value);
        LUMI_COMPONENT_LIST(LUMI_SLOT_CASE)
#undef LUMI_SLOT_CASE
    }
    return nullptr;
}

const std::byte* prefab_slot_bytes(const prefab& p, component_id id)
{
    return prefab_slot_bytes(const_cast<prefab&>(p), id);
}

prefab_handle add_prefab(prefab_library& library, std::string_view name,
                         const prefab& p)
{
    const prefab_handle existing = find_prefab(library, name);
    if (existing.valid()) {
        library.prefabs[existing.index] = p;
        return existing;
    }
    // Reserved whole, so a span over the names (prefab_asset_names) stays
    // valid while prefabs are added mid-frame.
    library.prefabs.reserve(MAX_PREFABS);
    library.names.reserve(MAX_PREFABS);
    if (library.prefabs.size() >= MAX_PREFABS) {
        std::fprintf(stderr,
                     "prefab: cannot add '%.*s', library is full (%u); "
                     "raise MAX_PREFABS\n",
                     static_cast<int>(name.size()), name.data(), MAX_PREFABS);
        return {};
    }
    library.prefabs.push_back(p);
    library.names.emplace_back(name);
    return prefab_handle{static_cast<uint32_t>(library.prefabs.size() - 1)};
}

prefab_handle find_prefab(const prefab_library& library, std::string_view name)
{
    for (size_t i = 0; i < library.names.size(); ++i)
        if (library.names[i] == name)
            return prefab_handle{static_cast<uint32_t>(i)};
    return {};
}

const prefab* get_prefab(const prefab_library& library, prefab_handle handle)
{
    if (!handle.valid() || handle.index >= library.prefabs.size())
        return nullptr;
    return &library.prefabs[handle.index];
}

entt::entity spawn_prefab(world& w, const prefab& source,
                          const float3& position)
{
    // A copy on the stack (a few hundred bytes) so the per-spawn values can be
    // written into it and every component emplaced with its final value,
    // rather than emplaced and then patched.
    prefab p                            = source;
    p.transform_value.position          = position;
    p.previous_transform_value.position = position;
    p.kinematic_value                   = kinematic{};
    p.sprite_animation_value.time       = 0.0f;
    p.particle_emitter_value.clock      = {};
    p.particle_emitter_value.spawned    = 0;

    const entt::entity entity = w.registry.create();
#define LUMI_EMPLACE_FROM_PREFAB(T) \
    emplace_from_prefab<T>(w.registry, entity, p);
    LUMI_COMPONENT_LIST(LUMI_EMPLACE_FROM_PREFAB)
#undef LUMI_EMPLACE_FROM_PREFAB
    return entity;
}

entt::entity spawn_prefab(world& w, prefab_handle handle,
                          const float3& position)
{
    const prefab* p = get_prefab(w.prefabs, handle);
    if (!p)
        return entt::null;
    const entt::entity entity = spawn_prefab(w, *p, position);
    w.registry.emplace_or_replace<prefab_link>(entity, prefab_link{handle});
    return entity;
}

prefab capture_entity(const world& w, entt::entity entity)
{
    prefab p{};
#define LUMI_CAPTURE_COMPONENT(T) capture_component<T>(w.registry, entity, p);
    LUMI_COMPONENT_LIST(LUMI_CAPTURE_COMPONENT)
#undef LUMI_CAPTURE_COMPONENT
    return p;
}

void apply_prefab(world& w, entt::entity entity, const prefab& p)
{
#define LUMI_APPLY_COMPONENT(T) apply_component<T>(w.registry, entity, p);
    LUMI_COMPONENT_LIST(LUMI_APPLY_COMPONENT)
#undef LUMI_APPLY_COMPONENT
}

}  // namespace lumi
