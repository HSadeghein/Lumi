#include "game/Game.hpp"

#include <algorithm>

void GameInit(GameState& game)
{
    game.player = { 120.0f, 336.0f, -12.0f, 48.0f, 64.0f, 24.0f };
    game.floor = { 0.0f, -80.0f, -100.0f, 2400.0f, 80.0f, 200.0f };
    game.velocityY = 0.0f;
    game.moveSpeed = 260.0f;
    game.jumpSpeed = 520.0f;
    game.gravity = 1400.0f;
    game.grounded = false;
}

void GameUpdate(GameState& game, const InputState& input, float deltaSeconds)
{
    float moveAxis = 0.0f;
    if (input.moveLeft)
    {
        moveAxis -= 1.0f;
    }
    if (input.moveRight)
    {
        moveAxis += 1.0f;
    }

    game.player.x += moveAxis * game.moveSpeed * deltaSeconds;
    const float minX = game.floor.x;
    const float maxX = game.floor.x + game.floor.w - game.player.w;
    game.player.x = std::clamp(game.player.x, minX, maxX);

    if (input.jumpPressed && game.grounded)
    {
        game.velocityY = game.jumpSpeed;
        game.grounded = false;
    }

    game.velocityY -= game.gravity * deltaSeconds;
    game.player.y += game.velocityY * deltaSeconds;

    const float floorTop = game.floor.y + game.floor.h;
    if (game.player.y <= floorTop)
    {
        game.player.y = floorTop;
        game.velocityY = 0.0f;
        game.grounded = true;
    }
}
