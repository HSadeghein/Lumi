#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include <entt/entity/fwd.hpp>

#include "core/handles.hpp"
#include "core/math.hpp"
#include "sim/components.hpp"

namespace lumi {

struct world;

// Most prefabs one library holds. Prefabs are registered at load time; the
// cap only exists so a runaway loader fails loudly instead of growing forever.
inline constexpr uint32_t MAX_PREFABS = 256;

// One kind of entity's starting components: every component in
// LUMI_COMPONENT_LIST has a slot, and `present` says which of them a spawned
// entity gets. Plain data like the components it holds, so prefabs are
// copied, stored in flat arrays and compared byte for byte.
//
// Build one with prefab_set<T>(p), which turns the component on and returns
// its slot to fill in. Components that are runtime state rather than
// authored values (previous_transform, kinematic, sprite_animation's clock)
// may be present, but their values are reset when spawning; see spawn_prefab.
struct prefab {
    uint64_t present = 0;
#define LUMI_PREFAB_SLOT(T) T T##_value{};
    LUMI_COMPONENT_LIST(LUMI_PREFAB_SLOT)
#undef LUMI_PREFAB_SLOT
};
static_assert(std::is_trivially_copyable_v<prefab>,
              "a prefab must stay plain data, like its components");

// The slot holding component T in `p`, whether or not T is present.
template <typename T>
T& prefab_slot(prefab& p);
template <typename T>
const T& prefab_slot(const prefab& p);
// T names a type here, which cannot be parenthesized.
// NOLINTBEGIN(bugprone-macro-parentheses)
#define LUMI_PREFAB_SLOT_ACCESS(T)                  \
    template <>                                     \
    inline T& prefab_slot<T>(prefab & p)            \
    {                                               \
        return p.T##_value;                         \
    }                                               \
    template <>                                     \
    inline const T& prefab_slot<T>(const prefab& p) \
    {                                               \
        return p.T##_value;                         \
    }
// NOLINTEND(bugprone-macro-parentheses)
LUMI_COMPONENT_LIST(LUMI_PREFAB_SLOT_ACCESS)
#undef LUMI_PREFAB_SLOT_ACCESS

// Turns component T on in `p` and returns its slot to fill in.
template <typename T>
T& prefab_set(prefab& p)
{
    p.present |= COMPONENT_BIT<T>;
    return prefab_slot<T>(p);
}

// Whether a spawn of `p` gets component T.
template <typename T>
bool prefab_has(const prefab& p)
{
    return (p.present & COMPONENT_BIT<T>) != 0;
}

// Turns component T off in `p`. Its slot keeps its value but is not spawned.
template <typename T>
void prefab_clear(prefab& p)
{
    p.present &= ~COMPONENT_BIT<T>;
}

// The same, by component_id for code that walks components at runtime (file
// reading and writing, the editor). The slot's bytes are the component.
[[nodiscard]] std::byte*       prefab_slot_bytes(prefab& p, component_id id);
[[nodiscard]] const std::byte* prefab_slot_bytes(const prefab& p,
                                                 component_id  id);

[[nodiscard]] inline uint64_t component_bit(component_id id)
{
    return uint64_t{1} << static_cast<uint32_t>(id);
}

// Every prefab the game knows, by handle and by name. Filled at load time
// (names are strings, so registering is not per-frame work); spawning reads
// it by handle only. Lives in `world`, so systems can spawn prefabs too.
struct prefab_library {
    std::vector<prefab>      prefabs{};
    std::vector<std::string> names{};
};

// Registers `p` under `name` and returns its handle. Registering a name that
// already exists replaces that prefab in place and returns the same handle,
// so a reload keeps every stored handle valid; entities already spawned keep
// their values. Returns an invalid handle, logging why, when the library is
// full.
prefab_handle add_prefab(prefab_library& library, std::string_view name,
                         const prefab& p);

// The handle registered under `name`, or an invalid one. Load-time lookup;
// per-frame code keeps the handle instead.
[[nodiscard]] prefab_handle find_prefab(const prefab_library& library,
                                        std::string_view      name);

// The prefab behind `handle`, or nullptr when the handle is invalid.
[[nodiscard]] const prefab* get_prefab(const prefab_library& library,
                                       prefab_handle         handle);

// Creates an entity with `p`'s components, its transform's min corner at
// `position`. Runtime state starts fresh rather than as authored:
// previous_transform starts at `position` (no interpolation streak from the
// origin), kinematic starts at its defaults, and sprite_animation starts its
// clip from the beginning. Does not allocate once EnTT's pools have grown to
// the level's entity count.
entt::entity spawn_prefab(world& w, const prefab& p, const float3& position);

// spawn_prefab for a registered prefab, plus a prefab_link naming it.
// Returns entt::null, creating nothing, when the handle is invalid.
entt::entity spawn_prefab(world& w, prefab_handle handle,
                          const float3& position);

// The prefab that would spawn `entity` as it is now: every component it has,
// with its current values. spawn_prefab(w, capture_entity(w, e), position)
// copies e (runtime state starting fresh, as for any spawn); saving it as a
// file makes a prefab of it. Editor and load time: not per-frame work.
[[nodiscard]] prefab capture_entity(const world& w, entt::entity entity);

// Makes `entity`'s components exactly `p`'s: adds what p has and the entity
// lacks, removes what the entity has and p lacks, and overwrites the rest
// with p's values. Runtime state is overwritten too, so edit a capture_entity
// of the same entity to change authored values and keep the rest.
void apply_prefab(world& w, entt::entity entity, const prefab& p);

}  // namespace lumi
