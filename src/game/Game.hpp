#pragma once

#include "input/Input.hpp"

// An axis-aligned box in world space. (x, y, z) is the min corner; y is up,
// z is depth (positive = away from the camera).
struct Box3
{
    float x, y, z;
    float w, h, d;
};

struct GameState
{
    Box3 player = { 120.0f, 336.0f, -12.0f, 48.0f, 64.0f, 24.0f };
    Box3 floor = { 0.0f, -80.0f, -100.0f, 2400.0f, 80.0f, 200.0f };
    float velocityY = 0.0f;
    float moveSpeed = 260.0f;
    float jumpSpeed = 520.0f;
    float gravity = 1400.0f;
    bool grounded = false;
};

void GameInit(GameState& game);
void GameUpdate(GameState& game, const InputState& input, float deltaSeconds);
