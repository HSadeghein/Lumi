#pragma once

#include <SDL3/SDL.h>

#include "render/sdl_backend.hpp"

namespace lumi {

struct input_state
{
    bool quit_requested = false;
    bool move_left = false;
    bool move_right = false;
    bool jump_pressed = false;
    bool jump_held = false;
    bool escape_pressed = false;
};

// Clears the flags consumed once per rendered frame (window/app level).
// Edge-triggered gameplay flags are deliberately left alone; see
// input_end_simulation_step.
void input_begin_frame(input_state& input);
void input_handle_event(input_state& input, const SDL_Event& event);
void input_update_keyboard_state(input_state& input, const sdl_backend& backend);

// Clears edge-triggered flags that the simulation consumes (jump_pressed).
// Called after the fixed-step loop advances at least one step, never on frames
// that advanced none: the simulation runs at a fixed rate while rendering runs
// at the display rate, so clearing these per rendered frame would discard
// presses that no game_update ever observed.
void input_end_simulation_step(input_state& input);

}  // namespace lumi
