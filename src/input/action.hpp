#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace lumi::input {

// The vocabulary of action-based input (docs/input.md). Game code reads
// actions, never keys: which control drives an action is data, in
// assets/input/default.bindings.
//
// Game actions and app actions are separate on purpose. Only game_action and
// game_axis reach sim/ (through action_frame) and recordings; app actions are
// resolved per rendered frame for the app loop, camera and tools, and never
// recorded, so a replay cannot toggle the free camera or reload shaders.
//
// The names below are identifiers, not display text. The bindings file looks
// actions up by them, and recordings store them so a file maps its bits to
// the current enums by name. Renaming one breaks existing bindings files and
// recordings; adding one breaks neither.

// Adding a game_action touches these places, and nothing else:
//   1. a value here, plus its name in GAME_ACTION_NAMES below;
//   2. a line in assets/input/default.bindings, under [gameplay];
//   3. the system that reads it (action_pressed / action_held), and a test.
// The same goes for game_axis, read with action_axis.
enum class game_action : uint32_t { jump, lane_in, lane_out, count };

inline constexpr std::array<std::string_view, (uint32_t)game_action::count>
    GAME_ACTION_NAMES = {"jump", "lane_in", "lane_out"};

enum class game_axis : uint32_t { move_x, count };

inline constexpr std::array<std::string_view, (uint32_t)game_axis::count>
    GAME_AXIS_NAMES = {"move_x"};

// Per rendered frame, never recorded, never seen by sim/. A new one is a value
// here, its name, a line in default.bindings under [app] or [free_camera], and
// whatever reads it from app_actions.
enum class app_action : uint32_t {
    quit,  // also raised by closing the window
    back,  // Esc: the editor may use it before it quits
    pause,
    reload_shaders,
    toggle_free_camera,
    fly_forward,
    fly_backward,
    fly_left,
    fly_right,
    fly_up,
    fly_down,
    fly_fast,
    mouse_look,  // look around with a free camera that does not capture
    count
};

inline constexpr std::array<std::string_view, (uint32_t)app_action::count>
    APP_ACTION_NAMES = {"quit",
                        "back",
                        "pause",
                        "reload_shaders",
                        "toggle_free_camera",
                        "fly_forward",
                        "fly_backward",
                        "fly_left",
                        "fly_right",
                        "fly_up",
                        "fly_down",
                        "fly_fast",
                        "mouse_look"};

// Mouse look, in pixels this frame (relative sources are not clamped).
enum class app_axis : uint32_t { look_x, look_y, count };

inline constexpr std::array<std::string_view, (uint32_t)app_axis::count>
    APP_AXIS_NAMES = {"look_x", "look_y"};

// Priority order: a context earlier in the list consumes a source before
// later ones see it (docs/input.md section 6). text_entry comes first so a
// focused text field swallows every key, the app's included; closing the
// window still quits because that is not a key.
enum class input_context : uint32_t {
    text_entry,
    app,
    free_camera,
    gameplay,
    count
};

inline constexpr std::array<std::string_view, (uint32_t)input_context::count>
    INPUT_CONTEXT_NAMES = {"text_entry", "app", "free_camera", "gameplay"};

inline constexpr uint32_t GAME_ACTION_COUNT   = (uint32_t)game_action::count;
inline constexpr uint32_t GAME_AXIS_COUNT     = (uint32_t)game_axis::count;
inline constexpr uint32_t APP_ACTION_COUNT    = (uint32_t)app_action::count;
inline constexpr uint32_t APP_AXIS_COUNT      = (uint32_t)app_axis::count;
inline constexpr uint32_t INPUT_CONTEXT_COUNT = (uint32_t)input_context::count;

// Actions and contexts are bit masks.
static_assert(GAME_ACTION_COUNT <= 32, "game_action no longer fits a mask");
static_assert(APP_ACTION_COUNT <= 32, "app_action no longer fits a mask");
static_assert(INPUT_CONTEXT_COUNT <= 32, "input_context no longer fits a mask");

constexpr uint32_t context_bit(input_context context)
{
    return 1u << static_cast<uint32_t>(context);
}

constexpr uint32_t action_bit(game_action action)
{
    return 1u << static_cast<uint32_t>(action);
}

constexpr uint32_t action_bit(app_action action)
{
    return 1u << static_cast<uint32_t>(action);
}

// Index of `name` in `names`, or COUNT when it is not there.
template <std::size_t COUNT>
constexpr uint32_t find_name(const std::array<std::string_view, COUNT>& names,
                             std::string_view                           name)
{
    for (uint32_t i = 0; i < COUNT; ++i)
        if (names[i] == name)
            return i;
    return static_cast<uint32_t>(COUNT);
}

}  // namespace lumi::input
