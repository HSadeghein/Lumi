#include "input/Input.hpp"

void InputBeginFrame(InputState& input)
{
    input.quitRequested = false;
    input.jumpPressed = false;
    input.escapePressed = false;
}

void InputHandleEvent(InputState& input, const SDL_Event& event)
{
    if (event.type == SDL_EVENT_QUIT)
    {
        input.quitRequested = true;
        return;
    }

    if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat)
    {
        if (event.key.key == SDLK_ESCAPE)
        {
            input.escapePressed = true;
        }
        else if (event.key.key == SDLK_SPACE || event.key.key == SDLK_W || event.key.key == SDLK_UP)
        {
            input.jumpPressed = true;
        }
    }
}

void InputUpdateKeyboardState(InputState& input)
{
    int keyCount = 0;
    const bool* keys = SDL_GetKeyboardState(&keyCount);
    if (!keys)
    {
        input.moveLeft = false;
        input.moveRight = false;
        input.jumpHeld = false;
        return;
    }

    input.moveLeft = keys[SDL_SCANCODE_A] || keys[SDL_SCANCODE_LEFT];
    input.moveRight = keys[SDL_SCANCODE_D] || keys[SDL_SCANCODE_RIGHT];
    input.jumpHeld = keys[SDL_SCANCODE_SPACE] || keys[SDL_SCANCODE_W] || keys[SDL_SCANCODE_UP];
}
