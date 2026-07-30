#include "render/Camera.hpp"

#include <algorithm>
#include <cmath>

namespace render {

Mat4 CameraComputeViewProjection(const Camera& camera, const GameState& game,
                                 float viewportWidth, float viewportHeight)
{
    const float floorLeft  = game.floor.x;
    const float floorRight = game.floor.x + game.floor.w;
    const float playerCenterX = game.player.x + game.player.w * 0.5f;

    float targetX = playerCenterX;
    const float halfViewWidth = viewportWidth * 0.5f;
    if (floorRight - floorLeft > viewportWidth) {
        targetX = std::clamp(targetX, floorLeft + halfViewWidth,
                             floorRight - halfViewWidth);
    } else {
        targetX = (floorLeft + floorRight) * 0.5f;
    }

    const Vec3 target = {targetX, camera.focusHeight, 0.0f};

    const float pitchRadians = camera.pitchDegrees * (3.14159265f / 180.0f);
    const Vec3  eye          = {target.x,
                                target.y + std::sin(pitchRadians) * camera.distance,
                                target.z + std::cos(pitchRadians) * camera.distance};

    const Mat4 view = LookAt(eye, target, Vec3{0.0f, 1.0f, 0.0f});

    // Compensate the vertical tilt so the focus plane keeps its original
    // world-unit-to-pixel scale, matching how the scene looked before it
    // gained real depth.
    const float halfHeight = (viewportHeight * 0.5f) / std::cos(pitchRadians);
    const Mat4  projection = Orthographic(-halfViewWidth, halfViewWidth,
                                          -halfHeight, halfHeight,
                                          camera.nearPlane, camera.farPlane);

    return Multiply(projection, view);
}

}  // namespace render
