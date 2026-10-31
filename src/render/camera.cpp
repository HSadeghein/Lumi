#include "render/camera.hpp"

#include <algorithm>
#include <cmath>

namespace lumi {

namespace {

constexpr float PI = 3.14159265f;

void camera_update_fly(camera& cam, const input::app_actions& actions,
                       float delta_seconds)
{
    if (cam.fly_captures_input ||
        app_held(actions, input::app_action::mouse_look)) {
        cam.fly_yaw_degrees +=
            app_axis_value(actions, input::app_axis::look_x) *
            cam.fly_degrees_per_pixel;
        cam.fly_pitch_degrees =
            std::clamp(cam.fly_pitch_degrees -
                           app_axis_value(actions, input::app_axis::look_y) *
                               cam.fly_degrees_per_pixel,
                       -89.0f, 89.0f);
    }

    const float  yaw_radians   = cam.fly_yaw_degrees * (PI / 180.0f);
    const float  pitch_radians = cam.fly_pitch_degrees * (PI / 180.0f);
    const float3 forward =
        float3{std::cos(pitch_radians) * std::cos(yaw_radians),
               std::sin(pitch_radians),
               std::cos(pitch_radians) * std::sin(yaw_radians)}
            .normalized();
    const float3 right = forward.cross(cam.up).normalized();

    float3 move{};
    if (app_held(actions, input::app_action::fly_forward))
        move += forward;
    if (app_held(actions, input::app_action::fly_backward))
        move -= forward;
    if (app_held(actions, input::app_action::fly_right))
        move += right;
    if (app_held(actions, input::app_action::fly_left))
        move -= right;
    if (app_held(actions, input::app_action::fly_up))
        move += cam.up;
    if (app_held(actions, input::app_action::fly_down))
        move -= cam.up;
    const float speed = cam.fly_move_units_per_sec *
                        (app_held(actions, input::app_action::fly_fast)
                             ? cam.fly_fast_multiplier
                             : 1.0f);
    if (move.length_squared() > 0.0f)
        cam.fly_position += move.normalized() * speed * delta_seconds;

    cam.eye    = cam.fly_position;
    cam.target = cam.eye + forward;
    cam.view   = float4x4::look_at(cam.eye, cam.target, cam.up);

    const float aspect = cam.viewport_height > 0.0f
                             ? cam.viewport_width / cam.viewport_height
                             : 1.0f;
    cam.projection =
        float4x4::perspective(cam.fly_fov_degrees * (PI / 180.0f), aspect,
                              cam.near_plane, cam.far_plane);
}

}  // namespace

float3 game_camera_target(const camera& cam, const camera_focus& focus,
                          float viewport_width)
{
    const float floor_left      = focus.pan_min_x;
    const float floor_right     = focus.pan_max_x;
    const float half_view_width = viewport_width * 0.5f;

    float target_x = focus.target.x;
    if (floor_right - floor_left > viewport_width) {
        target_x = std::clamp(target_x, floor_left + half_view_width,
                              floor_right - half_view_width);
    } else {
        target_x = (floor_left + floor_right) * 0.5f;
    }
    return {target_x, cam.focus_height, 0.0f};
}

void camera_update(camera& cam, const camera_focus& focus,
                   const input::app_actions& actions, float delta_seconds,
                   float viewport_width, float viewport_height)
{
    cam.viewport_width  = viewport_width;
    cam.viewport_height = viewport_height;

    // cam.free_mode is toggled by the caller, before the fixed-step loop runs,
    // so the same frame that enters free-fly mode also stops feeding its keys
    // to the player. This function only ever reads it.
    if (cam.free_mode) {
        camera_update_fly(cam, actions, delta_seconds);
        cam.view_projection = cam.projection * cam.view;
        return;
    }

    const float half_view_width = viewport_width * 0.5f;
    cam.target = game_camera_target(cam, focus, viewport_width);

    const float pitch_radians = cam.pitch_degrees * (3.14159265f / 180.0f);
    cam.eye = {cam.target.x,
               cam.target.y + std::sin(pitch_radians) * cam.distance,
               cam.target.z + std::cos(pitch_radians) * cam.distance};

    cam.view = float4x4::look_at(cam.eye, cam.target, cam.up);

    // Compensate the vertical tilt so the focus plane keeps its original
    // world-unit-to-pixel scale, matching how the scene looked before it
    // gained real depth.
    const float half_height =
        (viewport_height * 0.5f) / std::cos(pitch_radians);
    cam.projection =
        float4x4::orthographic(-half_view_width, half_view_width, -half_height,
                               half_height, cam.near_plane, cam.far_plane);

    cam.view_projection = cam.projection * cam.view;
}

camera_constants camera_gpu_constants(const camera& cam)
{
    // A zero viewport (a minimized window never reaches the draw path, but a
    // camera that was never updated would) would otherwise hand the shaders
    // infinities in the reciprocal fields.
    const float inverse_width =
        cam.viewport_width > 0.0f ? 1.0f / cam.viewport_width : 0.0f;
    const float inverse_height =
        cam.viewport_height > 0.0f ? 1.0f / cam.viewport_height : 0.0f;

    camera_constants constants{};
    constants.view            = cam.view;
    constants.projection      = cam.projection;
    constants.view_projection = cam.view_projection;
    constants.eye_position    = float4::from(cam.eye, 1.0f);
    constants.target_position = float4::from(cam.target, 1.0f);
    constants.viewport        = {cam.viewport_width, cam.viewport_height,
                                 inverse_width, inverse_height};
    constants.depth_range     = {cam.near_plane, cam.far_plane,
                                 cam.far_plane - cam.near_plane, 0.0f};
    return constants;
}

}  // namespace lumi
