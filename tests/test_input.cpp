// Action-based input (docs/input.md): bindings, resolution, step slicing and
// recordings, all without SDL.
#include <doctest.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "input/action_tracker.hpp"
#include "input/input_recording.hpp"

using namespace lumi::input;

namespace {

constexpr uint32_t PLAYING =
    context_bit(input_context::app) | context_bit(input_context::gameplay);

// The bindings, tracker and devices of one player, driven a frame at a time
// the way app::pump_events and app::run drive them.
struct input_rig {
    binding_set     bindings;
    action_tracker  tracker;
    device_state    devices;
    raw_event_queue events;
    uint32_t        contexts = PLAYING;

    explicit input_rig(std::string_view text)
    {
        REQUIRE(parse_bindings(text, bindings));
    }

    void press(uint16_t code)
    {
        set_key(devices, code, true);
        push_event(events, {{input_device::keyboard, code}, true, 0});
    }

    void release(uint16_t code)
    {
        set_key(devices, code, false);
        push_event(events, {{input_device::keyboard, code}, false, 0});
    }

    // Down and up again before the frame is resolved.
    void tap(uint16_t code)
    {
        press(code);
        release(code);
    }

    app_actions frame()
    {
        const app_actions actions =
            input_resolve_frame(tracker, bindings, devices, events, contexts);
        events.count            = 0;
        devices.mouse_deltas    = {};
        devices.close_requested = false;
        return actions;
    }

    // One frame that runs one step.
    action_frame step()
    {
        (void)frame();
        return input_take_step(tracker);
    }
};

constexpr std::string_view GAMEPLAY = R"(
[app]
back = key:Escape
[free_camera]
fly_forward = key:W
fly_right   = key:D
[gameplay]
move_x = -key:A, +key:D, pad:leftx dead_zone=0.2
jump   = key:W, pad:south
lane_in = -pad:lefty press_at=0.55 release_at=0.45
)";

float move_x(const action_frame& frame)
{
    return action_axis(frame, game_axis::move_x);
}

void connect_pad(device_state& devices)
{
    devices.pads[0].connected = true;
}

}  // namespace

TEST_CASE("A and D held together cancel; one alone gives -1 or +1")
{
    input_rig rig(GAMEPLAY);
    rig.press(key::A);
    CHECK(move_x(rig.step()) == -1.0f);
    rig.press(key::D);
    CHECK(move_x(rig.step()) == 0.0f);
    rig.release(key::A);
    CHECK(move_x(rig.step()) == 1.0f);
}

TEST_CASE("an analog stick goes through its dead zone and is rescaled")
{
    input_rig rig(GAMEPLAY);
    connect_pad(rig.devices);
    float& stick = rig.devices.pads[0].axes[(uint32_t)pad_axis::left_x];

    stick = 0.15f;  // inside the dead zone
    CHECK(move_x(rig.step()) == 0.0f);
    stick = 0.6f;  // (0.6 - 0.2) / 0.8
    CHECK(move_x(rig.step()) == doctest::Approx(0.5f).epsilon(0.001));
    stick = -1.0f;
    CHECK(move_x(rig.step()) == -1.0f);
}

TEST_CASE("an analog button does not chatter between its thresholds")
{
    input_rig rig(GAMEPLAY);
    connect_pad(rig.devices);
    float& stick = rig.devices.pads[0].axes[(uint32_t)pad_axis::left_y];

    stick = -0.5f;  // below press_at
    CHECK_FALSE(action_held(rig.step(), game_action::lane_in));
    stick                    = -0.56f;
    const action_frame press = rig.step();
    CHECK(action_pressed(press, game_action::lane_in));
    // Wobbling between 0.45 and 0.55 keeps it held, with no new press.
    for (const float value : {-0.47f, -0.54f, -0.46f, -0.53f}) {
        stick                    = value;
        const action_frame frame = rig.step();
        CHECK(action_held(frame, game_action::lane_in));
        CHECK_FALSE(action_pressed(frame, game_action::lane_in));
    }
    stick = -0.44f;
    CHECK(action_released(rig.step(), game_action::lane_in));
}

TEST_CASE("a tap within one frame still sets pressed")
{
    input_rig rig(GAMEPLAY);
    rig.tap(key::W);
    const action_frame frame = rig.step();
    CHECK(action_pressed(frame, game_action::jump));
    CHECK(action_released(frame, game_action::jump));
    CHECK_FALSE(action_held(frame, game_action::jump));
}

TEST_CASE(
    "a press waits for a step, and only the first step of a frame gets it")
{
    input_rig rig(GAMEPLAY);
    rig.press(key::W);
    (void)rig.frame();  // a frame that runs no step
    (void)rig.frame();
    // The next frame runs two steps.
    (void)rig.frame();
    const action_frame first  = input_take_step(rig.tracker);
    const action_frame second = input_take_step(rig.tracker);
    CHECK(action_pressed(first, game_action::jump));
    CHECK_FALSE(action_pressed(second, game_action::jump));
    CHECK(action_held(second, game_action::jump));
}

TEST_CASE("pause drops presses no step saw")
{
    input_rig rig(GAMEPLAY);
    rig.tap(key::W);
    (void)rig.frame();
    input_discard_pending(rig.tracker);
    CHECK_FALSE(
        action_pressed(input_take_step(rig.tracker), game_action::jump));
}

TEST_CASE("text_entry swallows every key, but closing the window still quits")
{
    input_rig rig(GAMEPLAY);
    rig.contexts |= context_bit(input_context::text_entry);
    rig.press(key::D);
    rig.press(key::ESCAPE);
    rig.devices.close_requested = true;
    const app_actions  app      = rig.frame();
    const action_frame step     = input_take_step(rig.tracker);
    CHECK(move_x(step) == 0.0f);
    CHECK_FALSE(app_pressed(app, app_action::back));
    CHECK(app_pressed(app, app_action::quit));
}

TEST_CASE("an active context consumes the keys it binds")
{
    input_rig rig(GAMEPLAY);
    rig.contexts |= context_bit(input_context::free_camera);
    rig.press(key::W);
    rig.press(key::A);
    const app_actions  app  = rig.frame();
    const action_frame step = input_take_step(rig.tracker);
    CHECK(app_held(app, app_action::fly_forward));
    CHECK_FALSE(action_pressed(step, game_action::jump));
    CHECK(move_x(step) == -1.0f);  // A is not a camera key here
}

TEST_CASE("sticky consume: leaving the free camera with a key held is no press")
{
    input_rig rig(GAMEPLAY);
    rig.contexts |= context_bit(input_context::free_camera);
    rig.press(key::D);
    CHECK(move_x(rig.step()) == 0.0f);

    rig.contexts = PLAYING;  // free camera off, D still down
    CHECK(move_x(rig.step()) == 0.0f);
    CHECK(move_x(rig.step()) == 0.0f);

    rig.release(key::D);
    (void)rig.step();
    rig.press(key::D);  // a fresh press is the player's
    CHECK(move_x(rig.step()) == 1.0f);
}

TEST_CASE("sticky consume holds a tap too, and frees the key once released")
{
    input_rig rig(GAMEPLAY);
    rig.contexts |= context_bit(input_context::free_camera);
    rig.press(key::W);
    CHECK_FALSE(action_pressed(rig.step(), game_action::jump));

    // Free camera off: W was still down at the last frame, so a release and
    // re-press before this one is still the camera's.
    rig.contexts = PLAYING;
    rig.tap(key::W);
    CHECK_FALSE(action_pressed(rig.step(), game_action::jump));
    rig.tap(key::W);  // W was up at the last frame: the player's now
    CHECK(action_pressed(rig.step(), game_action::jump));
}

TEST_CASE("sticky consume covers pad buttons, not only keys")
{
    input_rig rig("[app]\nback = pad:south\n[gameplay]\njump = pad:south\n");
    connect_pad(rig.devices);
    rig.devices.pads[0].buttons = 1u << PAD_BUTTON_SOUTH;
    push_event(rig.events,
               {{input_device::gamepad_button, PAD_BUTTON_SOUTH}, true, 0});
    CHECK(app_pressed(rig.frame(), app_action::back));
    CHECK_FALSE(action_held(input_take_step(rig.tracker), game_action::jump));

    rig.contexts = context_bit(input_context::gameplay);  // app off, still down
    CHECK_FALSE(action_held(rig.step(), game_action::jump));

    rig.devices.pads[0].buttons = 0;
    (void)rig.step();
    rig.devices.pads[0].buttons = 1u << PAD_BUTTON_SOUTH;
    CHECK(action_held(rig.step(), game_action::jump));
}

TEST_CASE("leaving a text field with a key held does not walk the player")
{
    input_rig rig(GAMEPLAY);
    rig.contexts |= context_bit(input_context::text_entry);
    rig.press(key::D);
    CHECK(move_x(rig.step()) == 0.0f);
    rig.contexts = PLAYING;
    CHECK(move_x(rig.step()) == 0.0f);
    rig.release(key::D);
    (void)rig.step();
    rig.press(key::D);
    CHECK(move_x(rig.step()) == 1.0f);
}

TEST_CASE("Ctrl+W fires no jump; Shift+W still does")
{
    input_rig rig(GAMEPLAY);
    rig.devices.modifiers = MOD_CTRL;
    rig.press(key::W);
    CHECK_FALSE(action_pressed(rig.step(), game_action::jump));
    rig.release(key::W);
    (void)rig.step();

    rig.devices.modifiers = MOD_SHIFT;
    rig.press(key::W);
    CHECK(action_pressed(rig.step(), game_action::jump));
}

TEST_CASE(
    "a binding that asks for Ctrl needs it, and a modifier key is bindable")
{
    input_rig rig(R"(
[app]
reload_shaders = key:S ctrl
fly_fast       = key:LCtrl
)");
    rig.contexts = context_bit(input_context::app);
    rig.press(key::S);
    CHECK_FALSE(app_pressed(rig.frame(), app_action::reload_shaders));
    rig.release(key::S);
    (void)rig.frame();

    rig.devices.modifiers = MOD_CTRL;
    rig.press(key::LCTRL);
    rig.press(key::S);
    const app_actions app = rig.frame();
    CHECK(app_pressed(app, app_action::reload_shaders));
    CHECK(app_held(app, app_action::fly_fast));
}

TEST_CASE("mouse look is relative: pixels, not clamped")
{
    input_rig rig("[app]\nlook_x = mouse:x\nlook_y = -mouse:y*0.5\n");
    rig.contexts = context_bit(input_context::app);
    rig.devices.mouse_deltas[(uint32_t)mouse_axis::x] = 40.0f;
    rig.devices.mouse_deltas[(uint32_t)mouse_axis::y] = 10.0f;
    const app_actions app                             = rig.frame();
    CHECK(app_axis_value(app, app_axis::look_x) == 40.0f);
    CHECK(app_axis_value(app, app_axis::look_y) == -5.0f);
}

TEST_CASE("bindings parse, serialize, and parse again to the same set")
{
    binding_set first;
    REQUIRE(parse_bindings(GAMEPLAY, first));
    REQUIRE(
        parse_bindings("[app]\nreload_shaders = key:F5 ctrl shift, "
                       "mouse:x2\nlook_x = mouse:x*0.15\n",
                       first));
    const std::string text = serialize_bindings(first);

    binding_set second;
    REQUIRE(parse_bindings(text, second));
    REQUIRE(second.count == first.count);
    // Serializing groups by context and action; compare as multisets.
    for (uint32_t i = 0; i < first.count; ++i) {
        bool found = false;
        for (uint32_t j = 0; j < second.count && !found; ++j)
            found = first.bindings[i] == second.bindings[j];
        CHECK_MESSAGE(found, text);
    }
    CHECK(serialize_bindings(second) == text);
}

TEST_CASE("bindings are kept sorted by context, one range per context")
{
    binding_set set;
    REQUIRE(
        parse_bindings("[gameplay]\njump = key:W\n[app]\nback = key:Escape\n"
                       "[gameplay]\nmove_x = -key:A, +key:D\n",
                       set));
    binding_set overrides;
    REQUIRE(parse_bindings("[free_camera]\nfly_up = key:E\n", overrides));
    apply_binding_overrides(set, overrides);

    REQUIRE(set.count == 5);
    CHECK(set.context_begin[INPUT_CONTEXT_COUNT] == set.count);
    for (uint32_t c = 0; c < INPUT_CONTEXT_COUNT; ++c)
        for (uint32_t i = set.context_begin[c]; i < set.context_begin[c + 1];
             ++i)
            CHECK(set.bindings[i].context == static_cast<input_context>(c));
    const auto size = [&](input_context context) {
        const auto c = static_cast<uint32_t>(context);
        return set.context_begin[c + 1] - set.context_begin[c];
    };
    CHECK(size(input_context::text_entry) == 0);
    CHECK(size(input_context::app) == 1);
    CHECK(size(input_context::free_camera) == 1);
    CHECK(size(input_context::gameplay) == 3);
}

TEST_CASE("the shipped bindings parse cleanly")
{
    binding_set set;
    CHECK(load_bindings_file(LUMI_INPUT_SOURCE_DIR "/default.bindings", set));
    CHECK(set.count > 10);
}

TEST_CASE("bad binding lines are skipped, good ones kept")
{
    binding_set set;
    CHECK_FALSE(
        parse_bindings("[gameplay]\njump = key:W, key:NoSuchKey\n"
                       "fly = key:A\n[nowhere]\n",
                       set));
    REQUIRE(set.count == 1);
    CHECK(set.bindings[0].source ==
          input_source{input_device::keyboard, key::W});
}

TEST_CASE("an override replaces only the actions it names")
{
    binding_set base;
    REQUIRE(parse_bindings(GAMEPLAY, base));
    binding_set overrides;
    REQUIRE(parse_bindings("[gameplay]\njump = key:Space\n", overrides));
    apply_binding_overrides(base, overrides);

    input_rig rig(GAMEPLAY);
    rig.bindings = base;
    rig.press(key::W);
    CHECK_FALSE(action_pressed(rig.step(), game_action::jump));
    rig.press(key::SPACE);
    CHECK(action_pressed(rig.step(), game_action::jump));
    rig.press(key::D);
    CHECK(move_x(rig.step()) == 1.0f);  // move_x kept its bindings
}

TEST_CASE("a recording round-trips through a file")
{
    std::vector<action_frame> steps(3);
    steps[0].pressed       = action_bit(game_action::jump);
    steps[1].held          = action_bit(game_action::lane_out);
    steps[2].axes[0]       = -1234;
    const std::string path = "test_input_roundtrip.lumiinput";
    REQUIRE(save_input_recording(path, steps));

    std::vector<action_frame> loaded;
    const bool                read = load_input_recording(path, loaded);
    std::remove(path.c_str());
    REQUIRE(read);
    REQUIRE(loaded.size() == 3);
    CHECK(loaded[0].pressed == steps[0].pressed);
    CHECK(loaded[1].held == steps[1].held);
    CHECK(loaded[2].axes[0] == -1234);
}

TEST_CASE("a recording maps actions by name, dropping the unknown ones")
{
    // Written by an older build: fewer actions, in another order, plus one
    // the current enum no longer has.
    std::vector<char> bytes;
    const auto        put = [&](const void* data, size_t size) {
        const char* p = static_cast<const char*>(data);
        bytes.insert(bytes.end(), p, p + size);
    };
    const auto put_u32 = [&](uint32_t v) {
        put(&v, sizeof(v));
    };
    const auto put_name = [&](const char* name) {
        put(name, std::strlen(name) + 1);
    };
    put("LUMIACTN", 8);
    put_u32(1);  // version
    put_u32(2);  // actions
    put_u32(1);  // axes
    put_name("retired");
    put_name("jump");
    put_name("move_x");
    put_u32(1);     // steps
    put_u32(0b11);  // held: retired + jump
    put_u32(0b10);  // pressed: jump
    put_u32(0);     // released
    const int16_t axis = 500;
    put(&axis, sizeof(axis));

    std::vector<action_frame> steps;
    REQUIRE(parse_input_recording(bytes, steps));
    REQUIRE(steps.size() == 1);
    CHECK(steps[0].held == action_bit(game_action::jump));
    CHECK(steps[0].pressed == action_bit(game_action::jump));
    CHECK(steps[0].axes[(uint32_t)game_axis::move_x] == 500);

    bytes.pop_back();  // truncated
    CHECK_FALSE(parse_input_recording(bytes, steps));
    CHECK(steps.empty());
}

TEST_CASE("control names round-trip")
{
    for (const char* text :
         {"key:A", "key:Z", "key:0", "key:7", "key:F1", "key:F12", "key:Space",
          "key:LShift", "mouse:right", "mouse:wheel_y", "pad:south",
          "pad:dpad_down", "pad:right_trigger"}) {
        const std::optional<input_source> source = parse_input_source(text);
        REQUIRE_MESSAGE(source, text);
        char out[64];
        format_input_source(*source, out, sizeof(out));
        CHECK(std::string(out) == text);
    }
    CHECK(parse_input_source("KEY:space") ==
          input_source{input_device::keyboard, key::SPACE});
    CHECK_FALSE(parse_input_source("key:F13"));
    CHECK_FALSE(parse_input_source("joystick:A"));
}
