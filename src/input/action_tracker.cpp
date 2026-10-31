#include "input/action_tracker.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

namespace lumi::input {

namespace {

bool test_bit(const source_bits& bits, uint32_t slot)
{
    return (bits[slot / 64] >> (slot % 64) & 1u) != 0;
}

void set_bit(source_bits& bits, uint32_t slot)
{
    bits[slot / 64] |= uint64_t{1} << (slot % 64);
}

// Sets bit `first + i` for every bit i of `mask`.
void set_bits(source_bits& bits, uint32_t first, uint64_t mask)
{
    for (; mask != 0; mask &= mask - 1)
        set_bit(bits, first + static_cast<uint32_t>(std::countr_zero(mask)));
}

// Every key and button down right now, as source slots (axes never are).
source_bits buttons_down(const device_state& devices)
{
    source_bits down{};
    std::copy(devices.keys.begin(), devices.keys.end(), down.begin());
    set_bits(down, source_slot({input_device::mouse_button, 0}),
             devices.mouse_buttons & ((uint64_t{1} << MOUSE_BUTTON_COUNT) - 1));
    uint32_t pad_buttons = 0;
    for (const gamepad_state& pad : devices.pads)
        if (pad.connected)
            pad_buttons |= pad.buttons;
    set_bits(down, source_slot({input_device::gamepad_button, 0}), pad_buttons);
    return down;
}

// Whether a key, mouse button or pad button is down. Player 1 reads every
// pad (multiplayer would give bindings a player index).
bool button_down(const device_state& devices, input_source source)
{
    switch (source.device) {
        case input_device::keyboard:
            return key_down(devices, source.code);
        case input_device::mouse_button:
            return source.code < 32 &&
                   (devices.mouse_buttons >> source.code & 1u) != 0;
        case input_device::gamepad_button:
            if (source.code >= PAD_BUTTON_COUNT)
                return false;
            for (const gamepad_state& pad : devices.pads)
                if (pad.connected && (pad.buttons >> source.code & 1u) != 0)
                    return true;
            return false;
        default:
            return false;
    }
}

// The raw value of an axis source: this frame's delta for the mouse, the
// pad axis furthest from rest for gamepads.
float axis_value(const device_state& devices, input_source source)
{
    if (source.device == input_device::mouse_axis)
        return source.code < MOUSE_AXIS_COUNT
                   ? devices.mouse_deltas[source.code]
                   : 0.0f;
    float best = 0.0f;
    if (source.code < PAD_AXIS_COUNT)
        for (const gamepad_state& pad : devices.pads)
            if (pad.connected &&
                std::fabs(pad.axes[source.code]) > std::fabs(best))
                best = pad.axes[source.code];
    return best;
}

// Ctrl, Alt and Gui must match exactly; Shift only when the binding asks for
// it. A modifier key's own bit is ignored, so LCtrl itself is bindable.
bool modifiers_match(const binding& b, const device_state& devices)
{
    if (b.source.device != input_device::keyboard)
        return true;
    const uint8_t held = devices.modifiers &
                         static_cast<uint8_t>(~modifier_of_key(b.source.code));
    const uint8_t compared =
        MOD_CTRL | MOD_ALT | MOD_GUI | (b.modifiers & MOD_SHIFT);
    return (held & compared) == b.modifiers;
}

// Dead zone, then rescaled so the value still reaches 1 at full tilt.
float apply_dead_zone(float value, float dead_zone)
{
    const float magnitude = std::fabs(value);
    if (magnitude <= dead_zone)
        return 0.0f;
    const float rescaled =
        dead_zone < 1.0f ? (magnitude - dead_zone) / (1.0f - dead_zone) : 0.0f;
    return value < 0.0f ? -rescaled : rescaled;
}

// What one context's bindings add up to this frame.
struct resolved {
    uint32_t held    = 0;
    uint32_t pressed = 0;
    // Absolute contributions (keys, sticks) are clamped to [-1, 1]; relative
    // ones (mouse deltas) are not.
    std::array<float, 8> absolute{};
    std::array<float, 8> relative{};
};
static_assert(GAME_AXIS_COUNT <= 8 && APP_AXIS_COUNT <= 8);

}  // namespace

app_actions input_resolve_frame(action_tracker&        tracker,
                                const binding_set&     bindings,
                                const device_state&    devices,
                                const raw_event_queue& events,
                                uint32_t               active_contexts)
{
    // Events, not snapshots, say what went down: a tap that went down and up
    // within one frame is still a press.
    source_bits went_down{};
    for (uint32_t i = 0; i < events.count; ++i)
        if (events.events[i].down)
            set_bit(went_down, source_slot(events.events[i].source));
    const source_bits down = buttons_down(devices);

    // Sources a higher-priority context claimed this frame or still holds
    // consumed. Contexts run in priority order, so that is every context
    // visited so far.
    source_bits blocked{};

    resolved game;
    resolved app;

    for (uint32_t c = 0; c < INPUT_CONTEXT_COUNT; ++c) {
        const auto     context = static_cast<input_context>(c);
        const uint32_t begin   = bindings.context_begin[c];
        const uint32_t end     = bindings.context_begin[c + 1];
        source_bits&   sticky  = tracker.consumed[c];

        source_bits claims{};
        if ((active_contexts & context_bit(context)) == 0) {
            std::fill(tracker.analog_latched.begin() + begin,
                      tracker.analog_latched.begin() + end, uint8_t{0});
        } else {
            if (context == input_context::text_entry)
                std::fill_n(claims.begin(), KEY_CODE_COUNT / 64, ~uint64_t{0});
            resolved& out = context == input_context::gameplay ? game : app;
            for (uint32_t i = begin; i < end; ++i) {
                const binding& b    = bindings.bindings[i];
                const uint32_t slot = source_slot(b.source);
                if (test_bit(blocked, slot)) {
                    tracker.analog_latched[i] = 0;
                    continue;
                }
                set_bit(claims, slot);

                const bool analog = is_axis(b.source.device);
                if (b.kind == binding_kind::button) {
                    const uint32_t action_mask = 1u << b.target;
                    if (analog) {
                        const float value   = axis_value(devices, b.source) *
                                              (b.scale < 0.0f ? -1.0f : 1.0f);
                        uint8_t&    latched = tracker.analog_latched[i];
                        if (!latched && value >= b.press_at) {
                            latched = 1;
                            out.pressed |= action_mask;
                        } else if (latched && value < b.release_at) {
                            latched = 0;
                        }
                        if (latched)
                            out.held |= action_mask;
                    } else if (modifiers_match(b, devices)) {
                        if (button_down(devices, b.source))
                            out.held |= action_mask;
                        if (test_bit(went_down, slot))
                            out.pressed |= action_mask;
                    }
                } else if (b.target < out.absolute.size()) {
                    if (b.source.device == input_device::mouse_axis)
                        out.relative[b.target] +=
                            axis_value(devices, b.source) * b.scale;
                    else if (analog)
                        out.absolute[b.target] +=
                            apply_dead_zone(axis_value(devices, b.source),
                                            b.dead_zone) *
                            b.scale;
                    else if (modifiers_match(b, devices) &&
                             button_down(devices, b.source))
                        out.absolute[b.target] += b.scale;
                }
            }
        }

        // Bindings of one context never block each other, so this context's
        // claims block only the contexts after it. A consumed source stays
        // consumed while it is down; released, it is free again.
        for (uint32_t w = 0; w < SOURCE_SLOT_WORDS; ++w) {
            blocked[w] |= claims[w] | sticky[w];
            sticky[w] = (sticky[w] | claims[w]) & down[w];
        }
    }

    // Game edges wait for a step. A release is a held action that let go, or
    // a tap that went down and up within this frame.
    const uint32_t released =
        (tracker.game_held & ~game.held) | (game.pressed & ~game.held);
    tracker.pending_pressed |= game.pressed;
    tracker.pending_released |= released;
    tracker.game_held = game.held;
    for (uint32_t a = 0; a < GAME_AXIS_COUNT; ++a)
        tracker.game_axes[a] =
            std::clamp(game.absolute[a] + game.relative[a], -1.0f, 1.0f);

    app_actions result;
    result.held    = app.held;
    result.pressed = app.pressed;
    if (devices.close_requested)
        result.pressed |= action_bit(app_action::quit);
    for (uint32_t a = 0; a < APP_AXIS_COUNT; ++a)
        result.axes[a] =
            std::clamp(app.absolute[a], -1.0f, 1.0f) + app.relative[a];
    return result;
}

action_frame input_take_step(action_tracker& tracker)
{
    action_frame frame;
    frame.held     = tracker.game_held;
    frame.pressed  = tracker.pending_pressed;
    frame.released = tracker.pending_released;
    for (uint32_t a = 0; a < GAME_AXIS_COUNT; ++a)
        frame.axes[a] = quantize_axis(tracker.game_axes[a]);
    input_discard_pending(tracker);
    return frame;
}

void input_discard_pending(action_tracker& tracker)
{
    tracker.pending_pressed  = 0;
    tracker.pending_released = 0;
}

}  // namespace lumi::input
