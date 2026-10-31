#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace lumi::input {

// SDL-free identity of a physical control. platform/sdl_input translates SDL
// into these; bindings and the resolver only ever see them.

enum class input_device : uint8_t {
    keyboard,
    mouse_button,
    mouse_axis,
    gamepad_button,
    gamepad_axis,
    count
};

// The codes per device. Keyboard codes are USB HID usages, numerically equal
// to SDL_Scancode, so they are layout-independent and stable without
// including SDL. Mouse buttons and gamepad buttons and axes are numerically
// equal to SDL's too; platform/sdl_input.cpp static_asserts it.
inline constexpr uint32_t KEY_CODE_COUNT     = 512;
inline constexpr uint32_t MOUSE_BUTTON_COUNT = 8;  // SDL numbers them from 1
inline constexpr uint32_t PAD_BUTTON_COUNT   = 32;
inline constexpr uint32_t MAX_GAMEPADS       = 4;

enum class mouse_axis : uint8_t { x, y, wheel_x, wheel_y, count };
inline constexpr uint32_t MOUSE_AXIS_COUNT = (uint32_t)mouse_axis::count;

enum class pad_axis : uint8_t {
    left_x,
    left_y,
    right_x,
    right_y,
    left_trigger,
    right_trigger,
    count
};
inline constexpr uint32_t PAD_AXIS_COUNT = (uint32_t)pad_axis::count;

// The keys the game cares about by name, for code and tests. Any other
// scancode is still bindable through the control-name table.
namespace key {
inline constexpr uint16_t A      = 4;
inline constexpr uint16_t D      = 7;
inline constexpr uint16_t E      = 8;
inline constexpr uint16_t F      = 9;
inline constexpr uint16_t Q      = 20;
inline constexpr uint16_t S      = 22;
inline constexpr uint16_t W      = 26;
inline constexpr uint16_t Y      = 28;
inline constexpr uint16_t ESCAPE = 41;
inline constexpr uint16_t SPACE  = 44;
inline constexpr uint16_t RIGHT  = 79;
inline constexpr uint16_t LEFT   = 80;
inline constexpr uint16_t DOWN   = 81;
inline constexpr uint16_t UP     = 82;
inline constexpr uint16_t LCTRL  = 224;
inline constexpr uint16_t LSHIFT = 225;
inline constexpr uint16_t LALT   = 226;
inline constexpr uint16_t LGUI   = 227;
inline constexpr uint16_t RCTRL  = 228;
inline constexpr uint16_t RSHIFT = 229;
inline constexpr uint16_t RALT   = 230;
inline constexpr uint16_t RGUI   = 231;
}  // namespace key

inline constexpr uint16_t MOUSE_BUTTON_RIGHT = 3;
inline constexpr uint16_t PAD_BUTTON_SOUTH   = 0;

// Modifier bits, in device_state::modifiers and binding::modifiers.
inline constexpr uint8_t MOD_CTRL  = 1u << 0;
inline constexpr uint8_t MOD_SHIFT = 1u << 1;
inline constexpr uint8_t MOD_ALT   = 1u << 2;
inline constexpr uint8_t MOD_GUI   = 1u << 3;

struct input_source {
    input_device device = input_device::keyboard;
    uint16_t     code   = 0;

    constexpr bool operator==(const input_source&) const = default;
};

// Every source as one flat index, for per-source bit sets and tables.
inline constexpr uint32_t SOURCE_SLOT_COUNT =
    KEY_CODE_COUNT + MOUSE_BUTTON_COUNT + MOUSE_AXIS_COUNT + PAD_BUTTON_COUNT +
    PAD_AXIS_COUNT;

// One bit per source slot: claimed, consumed and down sets in the resolver.
inline constexpr uint32_t SOURCE_SLOT_WORDS = (SOURCE_SLOT_COUNT + 63) / 64;
using source_bits = std::array<uint64_t, SOURCE_SLOT_WORDS>;

// The flat index of `source`; sources with an out-of-range code are clamped
// to the device's last slot, and the parser never produces them.
[[nodiscard]] uint32_t source_slot(input_source source);

// Whether the control is an axis (a value) rather than a button (up/down).
[[nodiscard]] constexpr bool is_axis(input_device device)
{
    return device == input_device::mouse_axis ||
           device == input_device::gamepad_axis;
}

// The modifier bit a key is itself (LCtrl is MOD_CTRL), else 0.
[[nodiscard]] uint8_t modifier_of_key(uint16_t code);

// "key:Space", "mouse:right", "mouse:x", "pad:south", "pad:leftx": the names
// the bindings file uses. Case-insensitive on parse. The table lives here,
// not in SDL, so the parser is tested headless.
[[nodiscard]] std::optional<input_source> parse_input_source(
    std::string_view text);

// The canonical "device:name" text for `source`, in a caller buffer of at
// least 32 characters; returns the written length.
uint32_t format_input_source(input_source source, char* out, uint32_t capacity);

}  // namespace lumi::input
