#pragma once

#include "game/game.hpp"
#include "core/math.hpp"

namespace lumi {

// A fixed-angle orthographic camera: it never rotates, it only tracks the
// player horizontally. The downward tilt is what reveals that the world is
// really 3D (you can see the depth/side faces of the floor and player)
// while the view still reads as a 2D side-scroller.
struct camera {
    float pitch_degrees = 25.0f;
    float distance      = 600.0f;
    float focus_height  = 150.0f;
    float near_plane    = 1.0f;
    float far_plane     = 2000.0f;
};

// Builds the combined view-projection matrix for the current frame, framing
// the player while staying within the floor's horizontal bounds.
float4x4 camera_compute_view_projection(const camera&     cam,
                                        const game_state& game,
                                        float             viewport_width,
                                        float             viewport_height);

}  // namespace lumi
