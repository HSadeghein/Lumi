#pragma once

namespace lumi {

// Everything the game reads from the player, as plain values. Filled by
// platform/sdl_input.cpp from SDL events and keyboard state, or by a replay
// file in the automated run mode, and read by the simulation, the camera and
// the app loop. Trivially copyable on purpose: a recording is just an array of
// these, one per simulation step.
struct input_state {
    bool quit_requested = false;
    bool move_left      = false;
    bool move_right     = false;
    bool jump_pressed   = false;
    bool jump_held      = false;
    bool escape_pressed = false;
    // Y: recompile any shader whose source file changed. Edge-triggered and
    // cleared per rendered frame, so holding the key reloads exactly once.
    bool reload_shaders_pressed = false;

    // F: toggle the free-fly debug camera on/off. Edge-triggered and cleared
    // per rendered frame, like reload_shaders_pressed.
    bool free_camera_toggled = false;
    // W/S and E/Q, held. Only meaningful while the free camera is active; the
    // fixed-angle camera ignores them.
    bool fly_forward  = false;
    bool fly_backward = false;
    bool fly_up       = false;
    bool fly_down     = false;
    // Mouse motion accumulated since the last rendered frame, in pixels.
    // Populated from relative mouse mode, which is only enabled while the
    // free camera is active; zero otherwise.
    float mouse_delta_x = 0.0f;
    float mouse_delta_y = 0.0f;
    // Right mouse button held: mouse look for a free camera that does not
    // capture the mouse. Level state, so it survives across frames.
    bool mouse_look_held = false;
    // Shift, held: the free camera flies faster (camera::fly_fast_multiplier).
    // Sits in what was padding, so sizeof(input_state) and recordings made
    // before it existed are unchanged.
    bool fly_fast = false;
    // Space: pause / resume the game while playing. Edge-triggered and
    // cleared per rendered frame. Also in padding, so the size is unchanged.
    bool pause_toggled = false;
};

// Clears the flags consumed once per rendered frame (window/app level).
// Edge-triggered gameplay flags are deliberately left alone; see
// input_end_simulation_step.
// mouse_dx/mouse_dy come from SDL, are used only while the free camera is
// active, but must always be reset here so a big mouse motion from before the
// camera was toggled on can't leak into the first frame after.
void input_begin_frame(input_state& input);

// Clears edge-triggered flags that the simulation consumes (jump_pressed).
// Called after the fixed-step loop advances at least one step, never on frames
// that advanced none: the simulation runs at a fixed rate while rendering runs
// at the display rate, so clearing these per rendered frame would discard
// presses that no game_update ever observed.
void input_end_simulation_step(input_state& input);

}  // namespace lumi
