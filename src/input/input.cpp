#include "input/input.hpp"

namespace lumi {

void input_begin_frame(input_state& input)
{
    input.quit_requested = false;
    input.escape_pressed = false;
}

void input_end_simulation_step(input_state& input)
{
    input.jump_pressed = false;
}

void input_handle_event(input_state& input, const SDL_Event& event)
{
    if (event.type == SDL_EVENT_QUIT)
    {
        input.quit_requested = true;
        return;
    }

    if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat)
    {
        if (event.key.key == SDLK_ESCAPE)
        {
            input.escape_pressed = true;
        }
        else if (event.key.key == SDLK_SPACE || event.key.key == SDLK_W || event.key.key == SDLK_UP)
        {
            input.jump_pressed = true;
        }
    }
}

void input_update_keyboard_state(input_state& input, const sdl_backend& backend)
{
    int key_count = 0;
    const bool* keys = backend.get_keyboard_state(&key_count);
    if (!keys)
    {
        input.move_left = false;
        input.move_right = false;
        input.jump_held = false;
        return;
    }

    input.move_left = keys[SDL_SCANCODE_A] || keys[SDL_SCANCODE_LEFT];
    input.move_right = keys[SDL_SCANCODE_D] || keys[SDL_SCANCODE_RIGHT];
    input.jump_held = keys[SDL_SCANCODE_SPACE] || keys[SDL_SCANCODE_W] || keys[SDL_SCANCODE_UP];
}

}  // namespace lumi
