#pragma once

#include <cstdint>

#include "core/shadow_cascades.hpp"

namespace lumi {

// How the sun's cascaded shadows are drawn. Owned by the renderer, edited live
// from the tools window's Look tab and set from the command line
// (--cascades). Where the sun is and whether it casts at all is scene data
// (sun_light in sim/world.hpp); this is only the quality/cost trade-off.
struct shadow_settings {
    // Cascades the view is split into, 1..MAX_SHADOW_CASCADES. 0 turns sun
    // shadows off and skips the shadow pass. Each cascade redraws the casters
    // it can see, so this is the main cost knob. The fixed game camera is
    // orthographic and gains little past 2; the free camera's perspective is
    // what more cascades are for.
    uint32_t cascade_count = 2;
    // Texels along one side of each cascade's tile. The atlas is 2x2 tiles,
    // so its side is twice this; changing it recreates the atlas.
    uint32_t resolution = 2048;
    // 0 = uniform splits, 1 = logarithmic. Only matters for perspective.
    float split_lambda = 0.75f;
    // Shadows end this far from the camera, in view depth (world units).
    float max_distance = 2500.0f;
    // How far a lookup is pushed off its surface, in texels: the main cure for
    // shadow acne. Too much detaches shadows from their casters.
    float normal_offset = 1.5f;
    // Depth bias on every lookup, in world units.
    float depth_bias = 1.0f;
    // How far a sprite's lookup moves towards the sun, in world units, to
    // clear the sprite's own cut-out: about half the widest sprite.
    float sprite_offset = 40.0f;
    // Four filtered taps (soft 3x3 edges) instead of one (2x2).
    bool soft_filter = true;
};

// What the last frame's shadow pass did: the cascades it fitted and how many
// mesh/box draws survived culling into each. Shown in the tools window.
struct shadow_stats {
    shadow_cascade_set cascades{};
    uint32_t           draws[MAX_SHADOW_CASCADES]{};
};

}  // namespace lumi
