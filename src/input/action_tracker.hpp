#pragma once

#include <array>
#include <cstdint>

#include "input/action.hpp"
#include "input/action_frame.hpp"
#include "input/bindings.hpp"
#include "input/device_state.hpp"

namespace lumi::input {

// Turns device state into actions once per rendered frame, and hands the game
// half to the fixed steps one action_frame at a time (docs/input.md sections
// 6 and 7). Data, owned by the app; nothing in it allocates.
struct action_tracker {
    // Game actions as of the last resolved frame.
    uint32_t                           game_held = 0;
    std::array<float, GAME_AXIS_COUNT> game_axes{};
    // Game edges since the last step, ORed per frame until a step takes them:
    // a frame that runs no step must not lose a press.
    uint32_t pending_pressed  = 0;
    uint32_t pending_released = 0;
    // Sticky consume: per context, the sources it consumed that are still
    // down. They stay blocked for lower contexts until released, even once
    // the context is inactive, so leaving the free camera with D held does
    // not walk the player. Keys and buttons only; axes are never sticky.
    std::array<source_bits, INPUT_CONTEXT_COUNT> consumed{};
    // Per binding: an analog source past press_at, until it drops below
    // release_at (hysteresis).
    std::array<uint8_t, MAX_BINDINGS> analog_latched{};
};

// The app's half of a resolved frame. Never recorded, never seen by sim/.
struct app_actions {
    uint32_t                          held    = 0;  // bit per app_action
    uint32_t                          pressed = 0;  // went down this frame
    std::array<float, APP_AXIS_COUNT> axes{};
};

[[nodiscard]] constexpr bool app_held(const app_actions& actions,
                                      app_action         action)
{
    return (actions.held & action_bit(action)) != 0;
}

[[nodiscard]] constexpr bool app_pressed(const app_actions& actions,
                                         app_action         action)
{
    return (actions.pressed & action_bit(action)) != 0;
}

[[nodiscard]] constexpr float app_axis_value(const app_actions& actions,
                                             app_axis           axis)
{
    return actions.axes[static_cast<uint32_t>(axis)];
}

// One linear pass over `bindings` (sorted by context, so each context is one
// range), visiting contexts in priority order. Only
// contexts in `active_contexts` (context_bit masks) read their bindings; an
// active context consumes every source it binds for the contexts after it.
// text_entry binds nothing and consumes the whole keyboard. Game edges are ORed into the tracker's pending
// edges; app actions are returned. Closing the window raises app quit.
app_actions input_resolve_frame(action_tracker&        tracker,
                                const binding_set&     bindings,
                                const device_state&    devices,
                                const raw_event_queue& events,
                                uint32_t               active_contexts);

// What the next fixed step sees: the game actions held now, plus every edge
// since the previous step, which it takes. A frame that runs N steps gives
// the edges to the first; all N share held and the axes.
[[nodiscard]] action_frame input_take_step(action_tracker& tracker);

// Drops edges no step will see: paused, or in Edit mode, so a jump pressed
// meanwhile does not fire on resume.
void input_discard_pending(action_tracker& tracker);

}  // namespace lumi::input
