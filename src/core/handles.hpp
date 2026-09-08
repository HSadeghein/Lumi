#pragma once

#include <cstdint>

namespace lumi {

// Opaque indices into a fixed-capacity resource pool (see assets.hpp). A
// handle is just the pool slot — no pointer, no name lookup — so storing one
// and later doing pool[handle] is the whole access pattern.
using texture_handle = uint32_t;
using shader_handle  = uint32_t;
using buffer_handle  = uint32_t;
using mesh_handle    = uint32_t;

inline constexpr uint32_t INVALID_HANDLE = UINT32_MAX;

}  // namespace lumi
