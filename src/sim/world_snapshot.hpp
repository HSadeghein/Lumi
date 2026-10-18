#pragma once

#include <vector>

#include <entt/entity/registry.hpp>

#include "sim/components.hpp"
#include "sim/world.hpp"

namespace lumi {

// One entity's value of component T inside a snapshot.
template <typename T>
struct snapshot_entry {
    entt::entity entity{};
    T            value{};
};

// A copy of everything play mode must undo: every entity with every component,
// plus the level-wide data. Components are plain values (see components.hpp),
// so a snapshot is a handful of flat arrays, one per component type.
//
// Editor-time only: capture() allocates, which is fine because it runs when
// the user presses Play, never inside a step. Prefabs are not captured; they
// are authoring data that play never changes.
struct world_snapshot {
    world_bounds              bounds{};
    world_environment         environment{};
    std::vector<entt::entity> entities{};
    // clang-format off
// NOLINTNEXTLINE(bugprone-macro-parentheses): T is a type, it cannot be wrapped.
#define LUMI_SNAPSHOT_ARRAY(T) std::vector<snapshot_entry<T>> T##_entries{};
    LUMI_COMPONENT_LIST(LUMI_SNAPSHOT_ARRAY)
#undef LUMI_SNAPSHOT_ARRAY
    // clang-format on
};

// The array in a world_snapshot that holds component T:
// `snapshot.*SNAPSHOT_ENTRIES<T>`. Generated from the component list, so a new
// component is snapshotted without touching this file.
template <typename T>
inline constexpr auto SNAPSHOT_ENTRIES = nullptr;
// clang-format off
#define LUMI_SNAPSHOT_ENTRIES(T) \
    template <>                  \
    inline constexpr auto SNAPSHOT_ENTRIES<T> = &world_snapshot::T##_entries;
LUMI_COMPONENT_LIST(LUMI_SNAPSHOT_ENTRIES)
#undef LUMI_SNAPSHOT_ENTRIES
// clang-format on

// Replaces `snapshot` with the current state of `w`. Reuses its arrays'
// capacity, so pressing Play repeatedly settles into no allocation.
void capture_world(const world& w, world_snapshot& snapshot);

// A hash of what a scene file would save: the level-wide data, and each
// entity's components with their authored values (component_fields.hpp) and
// its transform position. Runtime state - previous_transform, an emitter's
// clock - is left out, so the hash changes when the level is edited and not
// when a frozen world merely ticks. The editor compares it frame to frame to
// notice edits. Allocation-free; reads every entity once.
[[nodiscard]] uint64_t hash_world(const world& w);

// Makes `w` match `snapshot` again: entities spawned since are gone, destroyed
// ones are back, and every component has its captured value. Entities keep
// their ids when the registry allows it. Clears the destroy queue.
void restore_world(world& w, const world_snapshot& snapshot);

}  // namespace lumi
