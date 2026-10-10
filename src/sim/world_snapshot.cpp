#include "sim/world_snapshot.hpp"

#include <type_traits>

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

}  // namespace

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
