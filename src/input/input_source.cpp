#include "input/input_source.hpp"

#include <algorithm>
#include <array>
#include <cstring>

namespace lumi::input {

namespace {

struct control_name {
    std::string_view name;
    uint16_t         code;
};

// USB HID usages (= SDL_Scancode). Letters, digits and F-keys are generated
// in find_key / key_name; this table is everything else worth binding.
constexpr control_name KEY_NAMES[] = {
    {"Return", 40},     {"Escape", 41},      {"Backspace", 42},
    {"Tab", 43},        {"Space", 44},       {"Minus", 45},
    {"Equals", 46},     {"LeftBracket", 47}, {"RightBracket", 48},
    {"Backslash", 49},  {"Semicolon", 51},   {"Apostrophe", 52},
    {"Grave", 53},      {"Comma", 54},       {"Period", 55},
    {"Slash", 56},      {"CapsLock", 57},    {"PrintScreen", 70},
    {"ScrollLock", 71}, {"Pause", 72},       {"Insert", 73},
    {"Home", 74},       {"PageUp", 75},      {"Delete", 76},
    {"End", 77},        {"PageDown", 78},    {"Right", 79},
    {"Left", 80},       {"Down", 81},        {"Up", 82},
    {"LCtrl", 224},     {"LShift", 225},     {"LAlt", 226},
    {"LGui", 227},      {"RCtrl", 228},      {"RShift", 229},
    {"RAlt", 230},      {"RGui", 231},
};

constexpr control_name MOUSE_BUTTON_NAMES[] = {
    {"left", 1}, {"middle", 2}, {"right", 3}, {"x1", 4}, {"x2", 5},
};

constexpr control_name MOUSE_AXIS_NAMES[] = {
    {"x", 0},
    {"y", 1},
    {"wheel_x", 2},
    {"wheel_y", 3},
};

// SDL_GamepadButton order.
constexpr control_name PAD_BUTTON_NAMES[] = {
    {"south", 0},
    {"east", 1},
    {"west", 2},
    {"north", 3},
    {"back", 4},
    {"guide", 5},
    {"start", 6},
    {"left_stick", 7},
    {"right_stick", 8},
    {"left_shoulder", 9},
    {"right_shoulder", 10},
    {"dpad_up", 11},
    {"dpad_down", 12},
    {"dpad_left", 13},
    {"dpad_right", 14},
    {"misc1", 15},
};

// SDL_GamepadAxis order.
constexpr control_name PAD_AXIS_NAMES[] = {
    {"leftx", 0},  {"lefty", 1},        {"rightx", 2},
    {"righty", 3}, {"left_trigger", 4}, {"right_trigger", 5},
};

constexpr uint16_t KEY_A  = 4;
constexpr uint16_t KEY_1  = 30;  // 1..9 then 0 at 39
constexpr uint16_t KEY_0  = 39;
constexpr uint16_t KEY_F1 = 58;  // F1..F12 at 58..69

bool equal_ignoring_case(std::string_view a, std::string_view b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i) {
        const auto lower = [](char c) {
            return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        };
        if (lower(a[i]) != lower(b[i]))
            return false;
    }
    return true;
}

template <size_t COUNT>
std::optional<uint16_t> find_in(const control_name (&table)[COUNT],
                                std::string_view name)
{
    for (const control_name& entry : table)
        if (equal_ignoring_case(entry.name, name))
            return entry.code;
    return std::nullopt;
}

template <size_t COUNT>
std::string_view name_in(const control_name (&table)[COUNT], uint16_t code)
{
    for (const control_name& entry : table)
        if (entry.code == code)
            return entry.name;
    return {};
}

std::optional<uint16_t> find_key(std::string_view name)
{
    if (name.size() == 1) {
        const char c = name[0];
        if (c >= 'a' && c <= 'z')
            return static_cast<uint16_t>(KEY_A + (c - 'a'));
        if (c >= 'A' && c <= 'Z')
            return static_cast<uint16_t>(KEY_A + (c - 'A'));
        if (c == '0')
            return KEY_0;
        if (c >= '1' && c <= '9')
            return static_cast<uint16_t>(KEY_1 + (c - '1'));
    }
    if ((name.size() == 2 || name.size() == 3) &&
        (name[0] == 'F' || name[0] == 'f')) {
        int number = 0;
        for (size_t i = 1; i < name.size(); ++i) {
            if (name[i] < '0' || name[i] > '9')
                return find_in(KEY_NAMES, name);
            number = number * 10 + (name[i] - '0');
        }
        if (number >= 1 && number <= 12)
            return static_cast<uint16_t>(KEY_F1 + number - 1);
    }
    return find_in(KEY_NAMES, name);
}

// Writes `text` into out[0..capacity), NUL-terminated; returns its length.
uint32_t write_text(std::string_view text, char* out, uint32_t capacity)
{
    if (capacity == 0)
        return 0;
    const uint32_t length =
        std::min(static_cast<uint32_t>(text.size()), capacity - 1);
    std::memcpy(out, text.data(), length);
    out[length] = '\0';
    return length;
}

}  // namespace

uint32_t source_slot(input_source source)
{
    const auto clamped = [&](uint32_t count) {
        return std::min<uint32_t>(source.code, count - 1);
    };
    uint32_t base = 0;
    switch (source.device) {
        case input_device::keyboard:
            return clamped(KEY_CODE_COUNT);
        case input_device::mouse_button:
            return KEY_CODE_COUNT + clamped(MOUSE_BUTTON_COUNT);
        case input_device::mouse_axis:
            base = KEY_CODE_COUNT + MOUSE_BUTTON_COUNT;
            return base + clamped(MOUSE_AXIS_COUNT);
        case input_device::gamepad_button:
            base = KEY_CODE_COUNT + MOUSE_BUTTON_COUNT + MOUSE_AXIS_COUNT;
            return base + clamped(PAD_BUTTON_COUNT);
        case input_device::gamepad_axis:
        case input_device::count:
            break;
    }
    base = KEY_CODE_COUNT + MOUSE_BUTTON_COUNT + MOUSE_AXIS_COUNT +
           PAD_BUTTON_COUNT;
    return base + clamped(PAD_AXIS_COUNT);
}

uint8_t modifier_of_key(uint16_t code)
{
    switch (code) {
        case key::LCTRL:
        case key::RCTRL:
            return MOD_CTRL;
        case key::LSHIFT:
        case key::RSHIFT:
            return MOD_SHIFT;
        case key::LALT:
        case key::RALT:
            return MOD_ALT;
        case key::LGUI:
        case key::RGUI:
            return MOD_GUI;
        default:
            return 0;
    }
}

std::optional<input_source> parse_input_source(std::string_view text)
{
    const size_t colon = text.find(':');
    if (colon == std::string_view::npos)
        return std::nullopt;
    const std::string_view device = text.substr(0, colon);
    const std::string_view name   = text.substr(colon + 1);

    if (equal_ignoring_case(device, "key")) {
        if (const auto code = find_key(name))
            return input_source{input_device::keyboard, *code};
    } else if (equal_ignoring_case(device, "mouse")) {
        if (const auto code = find_in(MOUSE_BUTTON_NAMES, name))
            return input_source{input_device::mouse_button, *code};
        if (const auto code = find_in(MOUSE_AXIS_NAMES, name))
            return input_source{input_device::mouse_axis, *code};
    } else if (equal_ignoring_case(device, "pad")) {
        if (const auto code = find_in(PAD_BUTTON_NAMES, name))
            return input_source{input_device::gamepad_button, *code};
        if (const auto code = find_in(PAD_AXIS_NAMES, name))
            return input_source{input_device::gamepad_axis, *code};
    }
    return std::nullopt;
}

uint32_t format_input_source(input_source source, char* out, uint32_t capacity)
{
    char             generated[8] = {};
    std::string_view prefix;
    std::string_view name;
    switch (source.device) {
        case input_device::keyboard:
            prefix = "key:";
            if (source.code >= KEY_A && source.code < KEY_A + 26) {
                generated[0] = static_cast<char>('A' + (source.code - KEY_A));
                name         = generated;
            } else if (source.code >= KEY_1 && source.code <= KEY_0) {
                generated[0] =
                    source.code == KEY_0
                        ? '0'
                        : static_cast<char>('1' + source.code - KEY_1);
                name = generated;
            } else if (source.code >= KEY_F1 && source.code < KEY_F1 + 12) {
                const int number = source.code - KEY_F1 + 1;
                generated[0]     = 'F';
                generated[1]     = static_cast<char>('0' + number % 10);
                if (number >= 10) {
                    generated[1] = '1';
                    generated[2] = static_cast<char>('0' + number % 10);
                }
                name = generated;
            } else {
                name = name_in(KEY_NAMES, source.code);
            }
            break;
        case input_device::mouse_button:
            prefix = "mouse:";
            name   = name_in(MOUSE_BUTTON_NAMES, source.code);
            break;
        case input_device::mouse_axis:
            prefix = "mouse:";
            name   = name_in(MOUSE_AXIS_NAMES, source.code);
            break;
        case input_device::gamepad_button:
            prefix = "pad:";
            name   = name_in(PAD_BUTTON_NAMES, source.code);
            break;
        case input_device::gamepad_axis:
        case input_device::count:
            prefix = "pad:";
            name   = name_in(PAD_AXIS_NAMES, source.code);
            break;
    }
    if (name.empty())
        name = "?";

    std::array<char, 64> joined{};
    const uint32_t       prefix_length =
        write_text(prefix, joined.data(), static_cast<uint32_t>(joined.size()));
    const uint32_t name_length =
        write_text(name, joined.data() + prefix_length,
                   static_cast<uint32_t>(joined.size()) - prefix_length);
    return write_text({joined.data(), prefix_length + name_length}, out,
                      capacity);
}

}  // namespace lumi::input
