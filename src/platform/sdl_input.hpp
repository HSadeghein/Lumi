#pragma once

#include <SDL3/SDL.h>

#include "input/device_state.hpp"

namespace lumi::input {

// The SDL half of input: window events, keyboard, mouse and gamepads into
// device_state and raw_event_queue. Knows nothing of actions or bindings
// (input/ resolves those), so everything past this file is tested headless.
// Reports raw values: dead zones and scales belong to bindings.

// Starts a frame: zeroes the mouse deltas and the close request, and clears
// the event queue.
void input_begin_device_frame(device_state& devices, raw_event_queue& events);

// Records the transition `event` carries, if any. Focus loss and a pad
// disconnecting release everything they held (with up events), so no key
// stays stuck down. Opens gamepads as they connect.
void input_collect_event(device_state& devices, raw_event_queue& events,
                         const SDL_Event& event);

// Samples what is held: keyboard, modifiers, mouse buttons, pad buttons and
// axes. Once per frame, after the events.
void input_sample_devices(device_state& devices);

}  // namespace lumi::input
