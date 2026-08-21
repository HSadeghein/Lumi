#include "game/game.hpp"

#include <algorithm>

void game_init(game_state& game)
{
    game.player = { 120.0f, 336.0f, -12.0f, 48.0f, 64.0f, 24.0f };
    game.floor = { 0.0f, -80.0f, -100.0f, 2400.0f, 80.0f, 200.0f };
    game.velocity_y = 0.0f;
    game.move_speed = 260.0f;
    game.jump_speed = 520.0f;
    game.gravity = 1400.0f;
    game.grounded = false;
}

void game_update(game_state& game, const lumi::input_state& input,
                 float delta_seconds)
{
    float move_axis = 0.0f;
    if (input.move_left)
    {
        move_axis -= 1.0f;
    }
    if (input.move_right)
    {
        move_axis += 1.0f;
    }

    game.player.x += move_axis * game.move_speed * delta_seconds;
    const float min_x = game.floor.x;
    const float max_x = game.floor.x + game.floor.w - game.player.w;
    game.player.x = std::clamp(game.player.x, min_x, max_x);

    if (input.jump_pressed && game.grounded)
    {
        game.velocity_y = game.jump_speed;
        game.grounded = false;
    }

    game.velocity_y -= game.gravity * delta_seconds;
    game.player.y += game.velocity_y * delta_seconds;

    const float floor_top = game.floor.y + game.floor.h;
    if (game.player.y <= floor_top)
    {
        game.player.y = floor_top;
        game.velocity_y = 0.0f;
        game.grounded = true;
    }
}
