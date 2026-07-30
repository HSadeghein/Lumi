#pragma once

#include "game/Game.hpp"
#include "render/Math.hpp"

namespace render {

// A fixed-angle orthographic camera: it never rotates, it only tracks the
// player horizontally. The downward tilt is what reveals that the world is
// really 3D (you can see the depth/side faces of the floor and player)
// while the view still reads as a 2D side-scroller.
struct Camera {
    float pitchDegrees  = 25.0f;
    float distance      = 600.0f;
    float focusHeight   = 150.0f;
    float nearPlane     = 1.0f;
    float farPlane      = 2000.0f;
};

// Builds the combined view-projection matrix for the current frame, framing
// the player while staying within the floor's horizontal bounds.
Mat4 CameraComputeViewProjection(const Camera& camera, const GameState& game,
                                 float viewportWidth, float viewportHeight);

}  // namespace render
