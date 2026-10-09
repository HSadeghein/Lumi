#pragma once

#include "core/handles.hpp"
#include "core/tonemap_operator.hpp"

namespace lumi {

// How the post pass turns the lit HDR scene into the final image. Owned by
// the renderer, edited live from the overlay's "Tonemap" window and set from
// the command line (--tonemap, --exposure, --palette).
struct tonemap_settings {
    tonemap_operator op   = tonemap_operator::agx;
    agx_look         look = agx_look::base;
    // Exposure in stops: each +1 doubles the light going into the curve.
    float exposure_ev = 0.0f;

    // Snap every pixel to the nearest colour of `palette` (an assets palette).
    bool           palette_snap = false;
    palette_handle palette{};
    // How strongly the ordered dither mixes neighbouring palette colours, in
    // display-encoded units: 0 is a hard snap.
    float palette_dither = 0.15f;

    // Dither against 8-bit banding when not snapping, in 1/255 steps.
    float output_dither = 1.0f;
};

}  // namespace lumi
