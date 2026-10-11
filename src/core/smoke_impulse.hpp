#pragma once

#include <cstdint>

namespace lumi {

// What a one-off disturbance does to the volumetric smoke
// (docs/volumetric_smoke.md, section 9). Gameplay queues one with
// queue_smoke_impulse (sim/world.hpp).
//
// Adding a value touches these places, and nothing else:
//   1. the value here, its name in SMOKE_IMPULSE_TYPE_NAMES, the count;
//   2. the matching SMOKE_IMPULSE_* constant in shared/smoke_constants.h (the
//      renderer static_asserts the two agree in render/smoke_system.cpp);
//   3. its case in smoke/simulate/forces.hlsl and smoke/simulate/advect_medium.hlsl, and in
//      smoke_carve_system (sim/systems.cpp) if it leaves a carve.
enum class smoke_impulse_type : uint32_t {
    // An expansion from a point that also clears density within the
    // radius: the cloud is blown open, the way an explosion pushes it.
    blast = 0,
    // A line from `from` to `to`: a small push along it and a tunnel carved
    // through the smoke that closes over the impulse's lifetime.
    shot,
};
inline constexpr uint32_t SMOKE_IMPULSE_TYPE_COUNT = 2;
inline constexpr const char*
    SMOKE_IMPULSE_TYPE_NAMES[SMOKE_IMPULSE_TYPE_COUNT] = {"blast", "shot"};

}  // namespace lumi
