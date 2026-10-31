#pragma once

#include <array>
#include <cstdint>

#include "input/input_source.hpp"

namespace lumi::input {

// The hardware side of input: what every control is doing, with no notion of
// actions. Filled by platform/sdl_input once per rendered frame and read by
// input_resolve_frame. Raw values only: dead zones and scales belong to
// bindings.

struct gamepad_state {
    bool                              connected = false;
    uint32_t                          buttons   = 0;  // bit per pad button
    std::array<float, PAD_AXIS_COUNT> axes{};         // raw, [-1, 1]
};

// Snapshot of every control, refreshed each frame.
struct device_state {
    std::array<uint64_t, KEY_CODE_COUNT / 64> keys{};  // bit per scancode
    uint32_t mouse_buttons = 0;                        // bit per SDL button
    // Relative mouse axes (mouse_axis order): motion and wheel this frame.
    std::array<float, MOUSE_AXIS_COUNT> mouse_deltas{};
    uint8_t                             modifiers = 0;  // MOD_* bits
    // The window's close button, or the OS asking the app to quit. Not a
    // control, so no binding or context can swallow it.
    bool                                    close_requested = false;
    std::array<gamepad_state, MAX_GAMEPADS> pads{};
};

// One discrete transition, so a tap shorter than a frame is not lost.
struct raw_input_event {
    input_source source;
    bool         down         = false;
    uint64_t     timestamp_ns = 0;
};

// This frame's transitions, in arrival order. Fixed capacity: overflow is
// counted, never grown.
struct raw_event_queue {
    std::array<raw_input_event, 256> events{};
    uint32_t                         count   = 0;
    uint32_t                         dropped = 0;
};

inline void push_event(raw_event_queue& queue, const raw_input_event& event)
{
    if (queue.count < queue.events.size())
        queue.events[queue.count++] = event;
    else
        ++queue.dropped;
}

inline bool key_down(const device_state& devices, uint16_t code)
{
    return code < KEY_CODE_COUNT &&
           (devices.keys[code / 64] >> (code % 64) & 1u) != 0;
}

inline void set_key(device_state& devices, uint16_t code, bool down)
{
    if (code >= KEY_CODE_COUNT)
        return;
    const uint64_t bit = uint64_t{1} << (code % 64);
    if (down)
        devices.keys[code / 64] |= bit;
    else
        devices.keys[code / 64] &= ~bit;
}

}  // namespace lumi::input
