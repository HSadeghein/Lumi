#include "platform/sdl_input.hpp"

#include <algorithm>

namespace lumi::input {

namespace {

// input/ names controls by SDL's own numbers without including SDL.
static_assert(SDL_SCANCODE_COUNT <= KEY_CODE_COUNT);
static_assert(SDL_SCANCODE_A == key::A && SDL_SCANCODE_W == key::W &&
              SDL_SCANCODE_ESCAPE == key::ESCAPE &&
              SDL_SCANCODE_UP == key::UP && SDL_SCANCODE_LCTRL == key::LCTRL &&
              SDL_SCANCODE_RGUI == key::RGUI);
static_assert(SDL_BUTTON_X2 < MOUSE_BUTTON_COUNT &&
              SDL_BUTTON_RIGHT == MOUSE_BUTTON_RIGHT);
static_assert(SDL_GAMEPAD_BUTTON_COUNT <= PAD_BUTTON_COUNT &&
              SDL_GAMEPAD_BUTTON_SOUTH == PAD_BUTTON_SOUTH &&
              SDL_GAMEPAD_BUTTON_DPAD_RIGHT == 14);
static_assert(SDL_GAMEPAD_AXIS_COUNT == PAD_AXIS_COUNT &&
              SDL_GAMEPAD_AXIS_LEFTY == (int)pad_axis::left_y &&
              SDL_GAMEPAD_AXIS_RIGHT_TRIGGER == (int)pad_axis::right_trigger);

// The open gamepads, one per device_state::pads slot. SDL's gamepad API is
// process-wide state, so this mirrors it rather than owning anything that
// outlives SDL_Quit (which closes them all).
SDL_Gamepad* g_pads[MAX_GAMEPADS] = {};
// While the window is unfocused nothing reads as held.
bool g_focused = true;

void push(raw_event_queue& events, input_device device, uint16_t code,
          bool down, uint64_t timestamp)
{
    push_event(events, {{device, code}, down, timestamp});
}

// Up events for everything `pad` holds, then the pad reads as released.
void release_pad(gamepad_state& pad, raw_event_queue& events,
                 uint64_t timestamp)
{
    for (uint16_t button = 0; button < PAD_BUTTON_COUNT; ++button)
        if ((pad.buttons >> button & 1u) != 0)
            push(events, input_device::gamepad_button, button, false,
                 timestamp);
    pad.buttons = 0;
    pad.axes    = {};
}

// Up events for every held control, then nothing is held.
void release_all(device_state& devices, raw_event_queue& events,
                 uint64_t timestamp)
{
    for (uint16_t code = 0; code < KEY_CODE_COUNT; ++code)
        if (key_down(devices, code))
            push(events, input_device::keyboard, code, false, timestamp);
    for (uint16_t button = 0; button < MOUSE_BUTTON_COUNT; ++button)
        if ((devices.mouse_buttons >> button & 1u) != 0)
            push(events, input_device::mouse_button, button, false, timestamp);
    devices.keys          = {};
    devices.mouse_buttons = 0;
    devices.modifiers     = 0;
    for (gamepad_state& pad : devices.pads)
        release_pad(pad, events, timestamp);
}

int pad_slot(SDL_JoystickID id)
{
    for (int i = 0; i < (int)MAX_GAMEPADS; ++i)
        if (g_pads[i] && SDL_GetGamepadID(g_pads[i]) == id)
            return i;
    return -1;
}

}  // namespace

void input_begin_device_frame(device_state& devices, raw_event_queue& events)
{
    devices.mouse_deltas    = {};
    devices.close_requested = false;
    events.count            = 0;
    events.dropped          = 0;
}

void input_collect_event(device_state& devices, raw_event_queue& events,
                         const SDL_Event& event)
{
    const uint64_t timestamp = event.common.timestamp;
    switch (event.type) {
        case SDL_EVENT_QUIT:
            devices.close_requested = true;
            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            g_focused = false;
            release_all(devices, events, timestamp);
            break;
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
            g_focused = true;
            break;
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
            if (event.key.repeat ||
                (uint32_t)event.key.scancode >= KEY_CODE_COUNT)
                break;
            set_key(devices, (uint16_t)event.key.scancode, event.key.down);
            push(events, input_device::keyboard, (uint16_t)event.key.scancode,
                 event.key.down, timestamp);
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (event.button.button >= MOUSE_BUTTON_COUNT)
                break;
            if (event.button.down)
                devices.mouse_buttons |= 1u << event.button.button;
            else
                devices.mouse_buttons &= ~(1u << event.button.button);
            push(events, input_device::mouse_button, event.button.button,
                 event.button.down, timestamp);
            break;
        case SDL_EVENT_MOUSE_MOTION:
            devices.mouse_deltas[(uint32_t)mouse_axis::x] += event.motion.xrel;
            devices.mouse_deltas[(uint32_t)mouse_axis::y] += event.motion.yrel;
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            devices.mouse_deltas[(uint32_t)mouse_axis::wheel_x] +=
                event.wheel.x;
            devices.mouse_deltas[(uint32_t)mouse_axis::wheel_y] +=
                event.wheel.y;
            break;
        case SDL_EVENT_GAMEPAD_ADDED:
            if (pad_slot(event.gdevice.which) < 0)
                for (SDL_Gamepad*& pad : g_pads)
                    if (!pad) {
                        pad = SDL_OpenGamepad(event.gdevice.which);
                        break;
                    }
            break;
        case SDL_EVENT_GAMEPAD_REMOVED:
            if (const int slot = pad_slot(event.gdevice.which); slot >= 0) {
                release_pad(devices.pads[slot], events, timestamp);
                devices.pads[slot].connected = false;
                SDL_CloseGamepad(g_pads[slot]);
                g_pads[slot] = nullptr;
            }
            break;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        case SDL_EVENT_GAMEPAD_BUTTON_UP:
            if (const int slot = pad_slot(event.gbutton.which);
                slot >= 0 && event.gbutton.button < PAD_BUTTON_COUNT) {
                gamepad_state& pad = devices.pads[slot];
                if (event.gbutton.down)
                    pad.buttons |= 1u << event.gbutton.button;
                else
                    pad.buttons &= ~(1u << event.gbutton.button);
                push(events, input_device::gamepad_button, event.gbutton.button,
                     event.gbutton.down, timestamp);
            }
            break;
        default:
            break;
    }
}

void input_sample_devices(device_state& devices)
{
    if (!g_focused) {
        devices.keys          = {};
        devices.mouse_buttons = 0;
        devices.modifiers     = 0;
        for (gamepad_state& pad : devices.pads) {
            pad.buttons = 0;
            pad.axes    = {};
        }
        return;
    }

    int         key_count = 0;
    const bool* keys      = SDL_GetKeyboardState(&key_count);
    devices.keys          = {};
    if (keys)
        for (int code = 0; code < std::min<int>(key_count, KEY_CODE_COUNT);
             ++code)
            if (keys[code])
                set_key(devices, (uint16_t)code, true);

    const SDL_Keymod mods = SDL_GetModState();
    devices.modifiers     = 0;
    if (mods & SDL_KMOD_CTRL)
        devices.modifiers |= MOD_CTRL;
    if (mods & SDL_KMOD_SHIFT)
        devices.modifiers |= MOD_SHIFT;
    if (mods & SDL_KMOD_ALT)
        devices.modifiers |= MOD_ALT;
    if (mods & SDL_KMOD_GUI)
        devices.modifiers |= MOD_GUI;

    for (uint32_t slot = 0; slot < MAX_GAMEPADS; ++slot) {
        gamepad_state& pad = devices.pads[slot];
        pad.connected      = g_pads[slot] != nullptr;
        if (!pad.connected)
            continue;
        pad.buttons = 0;
        for (int button = 0; button < SDL_GAMEPAD_BUTTON_COUNT; ++button)
            if (SDL_GetGamepadButton(g_pads[slot], (SDL_GamepadButton)button))
                pad.buttons |= 1u << button;
        for (int axis = 0; axis < SDL_GAMEPAD_AXIS_COUNT; ++axis)
            pad.axes[axis] = std::clamp(
                SDL_GetGamepadAxis(g_pads[slot], (SDL_GamepadAxis)axis) /
                    32767.0f,
                -1.0f, 1.0f);
    }
}

}  // namespace lumi::input
