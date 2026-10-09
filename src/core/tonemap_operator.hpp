#pragma once

#include <cstdint>

namespace lumi {

// How the post pass maps the lit HDR scene down to displayable 0..1 values.
// Shared by the renderer's settings, the command line and the overlay.
//
// Adding an operator touches these places, and nothing else:
//   1. a value here, plus its name in TONEMAP_OPERATOR_NAMES below;
//   2. the matching TONEMAP_* constant in shared/post_constants.h (the
//      renderer static_asserts the two agree);
//   3. its curve and its case in apply_tonemap, in shared/tonemap.h.
enum class tonemap_operator : uint32_t {
    // Clamps to 1: anything brighter clips. For comparison and debugging.
    none = 0,
    // Troy Sobotka's AgX (Blender's default since 4.0): bright, saturated
    // light rolls off towards white instead of clipping to flat neon, with
    // little hue shift on the way.
    agx = 1,
};

inline constexpr uint32_t TONEMAP_OPERATOR_COUNT = 2;

// Display names, indexed by tonemap_operator. Also what --tonemap accepts.
inline constexpr const char* TONEMAP_OPERATOR_NAMES[TONEMAP_OPERATOR_COUNT] = {
    "none",
    "agx",
};

// AgX's three standard "looks": a grade applied after the curve, in its
// display-encoded output. Ignored by other operators.
enum class agx_look : uint32_t {
    // The neutral curve on its own.
    base = 0,
    // Warmer and less saturated, like aged film.
    golden = 1,
    // More contrast and saturation.
    punchy = 2,
};

inline constexpr uint32_t AGX_LOOK_COUNT = 3;

inline constexpr const char* AGX_LOOK_NAMES[AGX_LOOK_COUNT] = {
    "base",
    "golden",
    "punchy",
};

}  // namespace lumi
