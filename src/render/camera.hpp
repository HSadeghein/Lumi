#pragma once

#include "core/math.hpp"
#include "input/action_tracker.hpp"
#include "render/render_list.hpp"
#include "shared/camera_constants.h"

namespace lumi {

// A fixed-angle orthographic camera: it never rotates, it only tracks the
// player horizontally. The downward tilt is what reveals that the world is
// really 3D (you can see the depth/side faces of the floor and player)
// while the view still reads as a 2D side-scroller.
//
// Pressing F swaps this for a free-fly perspective camera (see free_mode)
// that is useful for inspecting the scene but plays no part in the game
// itself.
//
// The first block is authored; everything below it is derived and rewritten by
// camera_update() every frame, so the whole camera - parameters, resolved
// placement and matrices - lives in this one struct.
struct camera {
    // ---- Authored: fixed-angle mode -----------------------------------------
    float  pitch_degrees = 25.0f;
    float  distance      = 600.0f;
    float  focus_height  = 150.0f;
    float  near_plane    = 1.0f;
    float  far_plane     = 2000.0f;
    float3 up            = {0.0f, 1.0f, 0.0f};

    // ---- Authored: free-fly mode ---------------------------------------------
    float fly_fov_degrees        = 60.0f;
    float fly_move_units_per_sec = 500.0f;
    // Speed-up while input::app_action::fly_fast is held (Shift).
    float fly_fast_multiplier   = 4.0f;
    float fly_degrees_per_pixel = 0.15f;
    // Off: the mouse stays free for the UI, looking around only while the
    // right button is held. On: the mouse is captured for look. Either way the
    // player reads no input while the free camera flies (app::pump_events
    // turns the gameplay context off).
    bool fly_captures_input = false;

    // ---- Free-fly state, persisted across frames (toggled by F) -------------
    bool   free_mode         = false;
    float3 fly_position      = {0.0f, 150.0f, 600.0f};
    float  fly_yaw_degrees   = -90.0f;
    float  fly_pitch_degrees = 0.0f;

    // ---- Derived by camera_update ------------------------------------------
    float3   eye             = {};
    float3   target          = {};
    float    viewport_width  = 0.0f;
    float    viewport_height = 0.0f;
    float4x4 view            = float4x4::identity();
    float4x4 projection      = float4x4::identity();
    float4x4 view_projection = float4x4::identity();
};

// Whether the free camera currently owns the mouse.
[[nodiscard]] inline bool camera_captures_input(const camera& cam)
{
    return cam.free_mode && cam.fly_captures_input;
}

// Either frames `focus` (fixed-angle mode, cam.free_mode == false) or moves the
// camera from mouse look and the fly_* app actions (free-fly mode), then fills in the
// camera's derived placement and matrices for this frame. cam.free_mode itself
// is toggled by the caller (see app::pump_events), not by this function.
//
// `focus` is pure data rather than the simulation state, which is what keeps
// the renderer from having to know what a player is. delta_seconds is real
// elapsed time, not the fixed simulation step, so flying stays smooth
// regardless of the simulation rate.
void camera_update(camera& cam, const camera_focus& focus,
                   const input::app_actions& actions, float delta_seconds,
                   float viewport_width, float viewport_height);

// Where the fixed-angle game camera aims for `focus` in a viewport
// `viewport_width` wide - what camera_update gives cam.target outside
// free-fly mode. The same whether or not the free camera is flying, so
// anything anchored to the game view (the smoke domain) stays put while the
// free camera looks around.
[[nodiscard]] float3 game_camera_target(const camera&       cam,
                                        const camera_focus& focus,
                                        float               viewport_width);

// Packs the camera's derived state into the shared constant buffer the shaders
// declare (see src/shared/camera_constants.h). Call after camera_update.
[[nodiscard]] camera_constants camera_gpu_constants(const camera& cam);

}  // namespace lumi
