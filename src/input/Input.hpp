#pragma once

#include <SDL3/SDL.h>

struct InputState
{
    bool quitRequested = false;
    bool moveLeft = false;
    bool moveRight = false;
    bool jumpPressed = false;
    bool jumpHeld = false;
    bool escapePressed = false;
};

void InputBeginFrame(InputState& input);
void InputHandleEvent(InputState& input, const SDL_Event& event);
void InputUpdateKeyboardState(InputState& input);
