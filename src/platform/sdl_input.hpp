#pragma once

#include <SDL3/SDL.h>

#include "input/input.hpp"

namespace lumi {

// The SDL half of input: turns window events and keyboard state into
// input_state. Kept out of input/ so the simulation, which reads input_state,
// never needs SDL.

// Records the edge-triggered presses and mouse motion carried by `event`.
void input_handle_event(input_state& input, const SDL_Event& event);

// Samples the held keys (movement, jump, free-camera flying) once per frame.
void input_update_keyboard_state(input_state& input);

}  // namespace lumi
