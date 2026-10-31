#pragma once

#include <entt/entity/registry.hpp>

#include "input/action_frame.hpp"
#include "sim/schedule.hpp"
#include "sim/world.hpp"

// Shared setup for the simulation tests: a small level built with the same
// spawn calls the game uses, so a test exercises real gameplay code.
namespace test {

inline constexpr float STEP = 1.0f / 60.0f;

inline constexpr lumi::float3 FLOOR_POSITION{0.0f, -80.0f, -100.0f};
inline constexpr lumi::float3 FLOOR_SIZE{2400.0f, 80.0f, 200.0f};
inline constexpr lumi::float3 PLAYER_SIZE{32.0f, 56.0f, 48.0f};

// A floor whose top is at y = 0 spanning x 0..2400, and a player dropped
// from `player_position`.
inline entt::entity make_level(lumi::world&        w,
                               const lumi::float3& player_position)
{
    w.bounds = {0.0f, 2400.0f};
    lumi::spawn_box(w, FLOOR_POSITION, FLOOR_SIZE, {1, 1, 1, 1});
    return lumi::spawn_player(w, player_position, PLAYER_SIZE, {1, 0, 0, 1});
}

inline void run_steps(lumi::world& w, int steps,
                      const lumi::input::action_frame& actions = {})
{
    for (int i = 0; i < steps; ++i)
        lumi::simulate(w, actions, STEP);
}

// What a step sees while the player holds left (-1) or right (+1).
inline lumi::input::action_frame moving(float move_x)
{
    lumi::input::action_frame frame;
    frame.axes[(uint32_t)lumi::input::game_axis::move_x] =
        lumi::input::quantize_axis(move_x);
    return frame;
}

// The step a jump was pressed on.
inline lumi::input::action_frame jumping()
{
    lumi::input::action_frame frame;
    frame.held    = lumi::input::action_bit(lumi::input::game_action::jump);
    frame.pressed = lumi::input::action_bit(lumi::input::game_action::jump);
    return frame;
}

}  // namespace test
