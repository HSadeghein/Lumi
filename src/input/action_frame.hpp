#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

#include "input/action.hpp"

namespace lumi::input {

// What one fixed simulation step sees of the player: the only input sim/
// reads, and the unit of recording (and, later, of netcode). Data packet,
// trivially copyable. Axes are quantized to int16 here, at the boundary, so
// float noise from a gamepad never reaches a replay: the recorded integers
// are the truth.
struct action_frame {
    uint32_t held     = 0;  // bit per game_action
    uint32_t pressed  = 0;  // went down since the previous step
    uint32_t released = 0;  // went up since the previous step
    std::array<int16_t, GAME_AXIS_COUNT> axes{};  // [-AXIS_UNIT, AXIS_UNIT]
};

// What 1.0 on an axis quantizes to.
inline constexpr int16_t AXIS_UNIT = 32767;

[[nodiscard]] constexpr int16_t quantize_axis(float value)
{
    const float clamped = std::clamp(value, -1.0f, 1.0f);
    const float scaled  = clamped * static_cast<float>(AXIS_UNIT);
    return static_cast<int16_t>(scaled < 0.0f ? scaled - 0.5f : scaled + 0.5f);
}

// Gameplay queries: free functions, no state.
[[nodiscard]] constexpr bool action_held(const action_frame& frame,
                                         game_action         action)
{
    return (frame.held & action_bit(action)) != 0;
}

[[nodiscard]] constexpr bool action_pressed(const action_frame& frame,
                                            game_action         action)
{
    return (frame.pressed & action_bit(action)) != 0;
}

[[nodiscard]] constexpr bool action_released(const action_frame& frame,
                                             game_action         action)
{
    return (frame.released & action_bit(action)) != 0;
}

// The axis in [-1, 1].
[[nodiscard]] constexpr float action_axis(const action_frame& frame,
                                          game_axis           axis)
{
    return static_cast<float>(frame.axes[static_cast<uint32_t>(axis)]) /
           static_cast<float>(AXIS_UNIT);
}

}  // namespace lumi::input
