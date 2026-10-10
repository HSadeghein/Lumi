#pragma once

#include <cstdint>

namespace lumi {

inline constexpr uint32_t INVALID_INDEX = UINT32_MAX;

// An opaque index into a fixed-capacity resource pool (see assets.hpp). A
// handle is just the pool slot - no pointer, no name lookup - so storing one
// and later doing pool[handle.index] is the whole access pattern.
//
// Each resource kind gets its own handle type through the tag, so passing a
// mesh handle where a texture is expected is a compile error rather than a
// wrong picture. Default-constructed handles are invalid.
template <typename TAG>
struct handle {
    uint32_t index = INVALID_INDEX;

    [[nodiscard]] constexpr bool valid() const
    {
        return index != INVALID_INDEX;
    }
    friend constexpr bool operator==(handle, handle) = default;
};

using texture_handle         = handle<struct texture_tag>;
using shader_handle          = handle<struct shader_tag>;
using buffer_handle          = handle<struct buffer_tag>;
using mesh_handle            = handle<struct mesh_tag>;
using palette_handle         = handle<struct palette_tag>;
using prefab_handle          = handle<struct prefab_tag>;
using particle_effect_handle = handle<struct particle_effect_tag>;

}  // namespace lumi
