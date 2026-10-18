#include "sim/world_snapshot.hpp"

#include <type_traits>

#include "core/hash.hpp"
#include "sim/component_fields.hpp"

namespace lumi {

namespace {

template <typename T>
void capture_component(const world& w, world_snapshot& snapshot)
{
    auto& entries = snapshot.*SNAPSHOT_ENTRIES<T>;
    entries.clear();
    // Tag components (no data) have nothing to read back; presence is enough.
    for (const entt::entity entity : snapshot.entities) {
        if (!w.registry.all_of<T>(entity))
            continue;
        if constexpr (std::is_empty_v<T>)
            entries.push_back({entity, T{}});
        else
            entries.push_back({entity, w.registry.get<T>(entity)});
    }
}

template <typename T>
void restore_component(world& w, const world_snapshot& snapshot,
                       const std::vector<entt::entity>& restored)
{
    // Entries are in snapshot.entities order, so the entity an entry belongs
    // to is found by walking both lists once, in step.
    size_t next = 0;
    for (const snapshot_entry<T>& entry : snapshot.*SNAPSHOT_ENTRIES<T>) {
        while (snapshot.entities[next] != entry.entity)
            ++next;
        if constexpr (std::is_empty_v<T>)
            w.registry.emplace_or_replace<T>(restored[next]);
        else
            w.registry.emplace_or_replace<T>(restored[next], entry.value);
    }
}

// Folds the value bytes of every field in `fields` of the struct at `data`.
uint64_t hash_fields(uint64_t hash, std::span<const field_info> fields,
                     const void* data)
{
    const auto* bytes = static_cast<const std::byte*>(data);
    for (const field_info& field : fields)
        hash = hash_bytes(bytes + field.offset, field_value_size(field.type),
                          hash);
    return hash;
}

// Folds every entity holding T: which entity (by index, which survives a
// restore_world) and T's authored fields.
template <typename T>
uint64_t hash_component(const world& w, uint64_t hash)
{
    const auto* storage = w.registry.storage<T>();
    if (!storage)
        return hash;
    const component_id    id   = COMPONENT_ID_OF<T>;
    const component_info& info = get_component_info(id);
    hash                       = hash_bytes(&id, sizeof(id), hash);
    // Walked as the pool's entity set: iterating the storage itself would
    // yield the components.
    const entt::sparse_set& entities = *storage;
    for (const entt::entity entity : entities) {
        const auto index = entt::to_entity(entity);
        hash             = hash_bytes(&index, sizeof(index), hash);
        if constexpr (!std::is_empty_v<T>)
            hash = hash_fields(hash, info.fields, &storage->get(entity));
        // The one authored value no field table lists: spawning sets it.
        if constexpr (std::is_same_v<T, transform>)
            hash = hash_bytes(&storage->get(entity).position, sizeof(float3),
                              hash);
    }
    return hash;
}

}  // namespace

uint64_t hash_world(const world& w)
{
    uint64_t hash =
        hash_fields(FNV_OFFSET_BASIS, world_bounds_fields(), &w.bounds);
    hash = hash_fields(hash, world_environment_fields(), &w.environment);
#define LUMI_HASH_COMPONENT(T) hash = hash_component<T>(w, hash);
    LUMI_COMPONENT_LIST(LUMI_HASH_COMPONENT)
#undef LUMI_HASH_COMPONENT
    return hash;
}

void capture_world(const world& w, world_snapshot& snapshot)
{
    snapshot.bounds      = w.bounds;
    snapshot.environment = w.environment;

    snapshot.entities.clear();
    for (const auto [entity] : w.registry.storage<entt::entity>()->each())
        snapshot.entities.push_back(entity);

#define LUMI_CAPTURE(T) capture_component<T>(w, snapshot);
    LUMI_COMPONENT_LIST(LUMI_CAPTURE)
#undef LUMI_CAPTURE
}

void restore_world(world& w, const world_snapshot& snapshot)
{
    w.registry.clear();
    w.bounds                = snapshot.bounds;
    w.environment           = snapshot.environment;
    w.pending_destroy_count = 0;

    // The id the registry actually hands back may differ from the captured one
    // (its version can only grow), so entries are matched by position.
    std::vector<entt::entity> restored;
    restored.reserve(snapshot.entities.size());
    for (const entt::entity entity : snapshot.entities)
        restored.push_back(w.registry.create(entity));

#define LUMI_RESTORE(T) restore_component<T>(w, snapshot, restored);
    LUMI_COMPONENT_LIST(LUMI_RESTORE)
#undef LUMI_RESTORE
}

}  // namespace lumi
