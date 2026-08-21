#include "render/camera.hpp"

#include <algorithm>
#include <cmath>

namespace lumi {

mat4 camera_compute_view_projection(const camera& cam, const game_state& game,
                                    float viewport_width,
                                    float viewport_height)
{
    const float floor_left  = game.floor.x;
    const float floor_right = game.floor.x + game.floor.w;
    const float player_center_x = game.player.x + game.player.w * 0.5f;

    float target_x = player_center_x;
    const float half_view_width = viewport_width * 0.5f;
    if (floor_right - floor_left > viewport_width) {
        target_x = std::clamp(target_x, floor_left + half_view_width,
                              floor_right - half_view_width);
    } else {
        target_x = (floor_left + floor_right) * 0.5f;
    }

    const vec3 target = {target_x, cam.focus_height, 0.0f};

    const float pitch_radians = cam.pitch_degrees * (3.14159265f / 180.0f);
    const vec3  eye           = {target.x,
                                 target.y + std::sin(pitch_radians) * cam.distance,
                                 target.z + std::cos(pitch_radians) * cam.distance};

    const mat4 view = mat4::look_at(eye, target, vec3{0.0f, 1.0f, 0.0f});

    // Compensate the vertical tilt so the focus plane keeps its original
    // world-unit-to-pixel scale, matching how the scene looked before it
    // gained real depth.
    const float half_height = (viewport_height * 0.5f) / std::cos(pitch_radians);
    const mat4  projection  = mat4::orthographic(-half_view_width,
                                                 half_view_width, -half_height,
                                                 half_height, cam.near_plane,
                                                 cam.far_plane);

    return projection * view;
}

}  // namespace lumi
