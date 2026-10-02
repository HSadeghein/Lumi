#pragma once

#include <cstdint>

namespace lumi {

// Every kind of light the renderer can evaluate. Shared by the simulation
// (the light component), the render list and the editor, so it lives in core
// rather than in either half.
//
// Adding a type touches these places, and nothing else:
//   1. a value here, plus its name in LIGHT_TYPE_NAMES below;
//   2. the matching LIGHT_TYPE_* constant in shared/light_constants.h (the
//      renderer static_asserts the two agree);
//   3. an evaluate_*_light function and its case in evaluate_light, in
//      shared/lighting.h;
//   4. if the type needs fields gpu_light does not carry yet, packing them in
//      make_gpu_light (renderer.cpp) and editing them in the light editor.
enum class light_type : uint32_t {
    point = 0,
};

constexpr uint32_t LIGHT_TYPE_COUNT = 1;

// Display names, indexed by light_type.
constexpr const char* LIGHT_TYPE_NAMES[LIGHT_TYPE_COUNT] = {
    "Point",
};

}  // namespace lumi
