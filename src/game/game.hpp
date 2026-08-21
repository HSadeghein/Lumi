#pragma once

#include "input/input.hpp"

// An axis-aligned box in world space. (x, y, z) is the min corner; y is up,
// z is depth (positive = away from the camera).
struct box3
{
    float x, y, z;
    float w, h, d;
};

struct game_state
{
    box3 player = { 120.0f, 336.0f, -12.0f, 48.0f, 64.0f, 24.0f };
    box3 floor = { 0.0f, -80.0f, -100.0f, 2400.0f, 80.0f, 200.0f };
    float velocity_y = 0.0f;
    float move_speed = 260.0f;
    float jump_speed = 520.0f;
    float gravity = 1400.0f;
    bool grounded = false;
};

void game_init(game_state& game);
void game_update(game_state& game, const lumi::input_state& input,
                 float delta_seconds);
