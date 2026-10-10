#pragma once

#include <array>
#include <cstdint>

#include "core/math.hpp"

namespace lumi {

// Cascaded shadow maps for the sun, as pure math: where each cascade sits and
// what it sees. No GPU here, so the fitting is unit-tested headless; the
// renderer turns the result into draws (render/shadow_map.hpp) and the
// composite pass samples it (shared/shadow_constants.h).
//
// How the cascades are fitted, and why:
//   * Depth: the camera's view depth is clipped to the range the scene actually
//     occupies (rounded out to DEPTH_QUANTUM so small motion does not move the
//     splits), then split by the practical scheme - a blend of uniform and
//     logarithmic splits. The fixed game camera is orthographic, so most of
//     its near..far range is empty; fitting to the scene is what keeps every
//     cascade's texels on geometry.
//   * Footprint: each slice of the view volume is boxed in light space. The
//     box's size is rounded up to EXTENT_QUANTUM and its corner snapped to whole
//     texels, so while the camera only pans - all the game camera ever does -
//     the texel grid stays fixed to the world and shadow edges do not shimmer.
//   * Light depth: spans every caster in the scene, not just the slice, so a
//     tall building outside the view still throws its shadow into it.

// Most cascades the sun's shadow may be split into. The shadow atlas is a 2x2
// grid of tiles, one per cascade, so this is also its tile count.
inline constexpr uint32_t MAX_SHADOW_CASCADES = 4;

// Axis-aligned box in world units.
struct bounds3 {
    float3 min{};
    float3 max{};
};

// A box's extent as the light sees it: light-space x/y, depth ignored.
struct light_footprint {
    float min_x = 0.0f;
    float max_x = 0.0f;
    float min_y = 0.0f;
    float max_y = 0.0f;
};

// What fit_shadow_cascades needs to know about the view and the scene.
struct shadow_fit_input {
    // The camera the shadows are seen through.
    float4x4 view            = float4x4::identity();
    float4x4 view_projection = float4x4::identity();
    float    near_plane      = 1.0f;
    float    far_plane       = 1000.0f;
    // Direction the sunlight travels, from the sun into the scene.
    float3 light_direction{0.0f, -1.0f, 0.0f};
    // Everything that casts or receives a shadow this frame.
    bounds3 scene{};
    // 1..MAX_SHADOW_CASCADES; 0 fits nothing.
    uint32_t cascade_count = 1;
    // Texels along one side of a cascade's tile.
    uint32_t resolution = 1024;
    // 0 = uniform splits, 1 = logarithmic; perspective views want ~0.75.
    float split_lambda = 0.75f;
    // Shadows end this far from the camera, in view depth.
    float max_distance = 1e30f;
};

// One cascade: a light-space orthographic box.
struct shadow_cascade {
    // World to the cascade's clip space: x, y in [-1, 1], depth in [0, 1].
    float4x4        view_projection = float4x4::identity();
    light_footprint footprint{};
    // World units one texel spans (the larger of its two sides).
    float texel_world_size = 0.0f;
    // World units between depth 0 and depth 1.
    float depth_range = 0.0f;
    // The slice of camera view depth this cascade is meant for.
    float split_near = 0.0f;
    float split_far  = 0.0f;
};

struct shadow_cascade_set {
    std::array<shadow_cascade, MAX_SHADOW_CASCADES> cascades{};
    // Rotation only: world to light space, the frame footprints are in.
    float4x4 light_view = float4x4::identity();
    // Cascades fitted; 0 when nothing is in view or shadows are off.
    uint32_t count = 0;
};

// Fits up to input.cascade_count cascades. Returns count == 0 when there is
// nothing to shadow: no cascades asked for, or the scene is out of view.
[[nodiscard]] shadow_cascade_set fit_shadow_cascades(
    const shadow_fit_input& input);

// `box` as the light sees it, in the set's light space.
[[nodiscard]] light_footprint light_space_footprint(const float4x4& light_view,
                                                    const bounds3&  box);

// Whether something with footprint `f` can throw shadow into `cascade`. Depth
// is not checked: every caster between the sun and the cascade counts.
[[nodiscard]] inline bool footprint_overlaps(const shadow_cascade&  cascade,
                                             const light_footprint& f)
{
    const light_footprint& c = cascade.footprint;
    return f.max_x >= c.min_x && f.min_x <= c.max_x && f.max_y >= c.min_y &&
           f.min_y <= c.max_y;
}

}  // namespace lumi
