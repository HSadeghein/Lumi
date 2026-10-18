#include "platform/sdl_input.hpp"

namespace lumi {

void input_handle_event(input_state& input, const SDL_Event& event)
{
    if (event.type == SDL_EVENT_QUIT) {
        input.quit_requested = true;
        return;
    }

    if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat) {
        // With Ctrl held, letters are editor shortcuts (Ctrl+Y redo, Ctrl+S
        // save...), not game or camera keys.
        const bool        ctrl = (event.key.mod & SDL_KMOD_CTRL) != 0;
        const SDL_Keycode key  = event.key.key;
        if (key == SDLK_ESCAPE)
            input.escape_pressed = true;
        else if (!ctrl && key == SDLK_SPACE)
            input.pause_toggled = true;
        else if (!ctrl && (key == SDLK_W || key == SDLK_UP))
            input.jump_pressed = true;
        else if (!ctrl && key == SDLK_Y)
            input.reload_shaders_pressed = true;
        else if (!ctrl && key == SDLK_F)
            input.free_camera_toggled = true;
    } else if ((event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                event.type == SDL_EVENT_MOUSE_BUTTON_UP) &&
               event.button.button == SDL_BUTTON_RIGHT) {
        input.mouse_look_held = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
    } else if (event.type == SDL_EVENT_MOUSE_MOTION) {
        input.mouse_delta_x += event.motion.xrel;
        input.mouse_delta_y += event.motion.yrel;
    }
}

void input_update_keyboard_state(input_state& input)
{
    int         key_count = 0;
    const bool* keys      = SDL_GetKeyboardState(&key_count);
    if (!keys) {
        input.move_left    = false;
        input.move_right   = false;
        input.jump_held    = false;
        input.fly_forward  = false;
        input.fly_backward = false;
        input.fly_up       = false;
        input.fly_down     = false;
        input.fly_fast     = false;
        return;
    }

    input.move_left  = keys[SDL_SCANCODE_A] || keys[SDL_SCANCODE_LEFT];
    input.move_right = keys[SDL_SCANCODE_D] || keys[SDL_SCANCODE_RIGHT];
    input.jump_held  = keys[SDL_SCANCODE_W] || keys[SDL_SCANCODE_UP];

    // Ctrl+S, Ctrl+D... are editor shortcuts: they must not also fly the
    // free camera. The game itself has no Ctrl binding.
    const bool ctrl = keys[SDL_SCANCODE_LCTRL] || keys[SDL_SCANCODE_RCTRL];
    if (ctrl) {
        input.move_left  = false;
        input.move_right = false;
    }
    input.fly_forward  = keys[SDL_SCANCODE_W] && !ctrl;
    input.fly_backward = keys[SDL_SCANCODE_S] && !ctrl;
    input.fly_up       = keys[SDL_SCANCODE_E] && !ctrl;
    input.fly_down     = keys[SDL_SCANCODE_Q] && !ctrl;
    input.fly_fast     = keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT];
}

}  // namespace lumi
