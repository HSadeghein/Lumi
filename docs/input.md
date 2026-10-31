# Action-based input

Status: **implemented**, except the rebinding panel (section 10) and
per-step event draining (the upgrade in section 7). It replaced `input_state`
and the hardcoded keys in `platform/sdl_input.cpp`. Lane input (Phase 2 in
`ENGINE_PLAN.md`) lands on top of it: `lane_in` / `lane_out` are bound, no
system reads them yet.

Where the code differs from the design below:

- **`text_entry` comes first** in `input_context`, before `app`: a focused
  text field swallows every key, Esc and Y included. Closing the window is
  `device_state::close_requested`, not a key, so it still raises `quit`.
- **The free camera locks the player out.** While it flies, `gameplay` is
  not an active context at all, so no key, arrow or pad moves the player;
  the camera's own keys stay consumed until released, so leaving it with D
  held does not walk. `fly_captures_input` only decides whether the mouse is
  captured.
- **Sticky consume** is per source (keys, mouse and pad buttons), not just
  keys: `action_tracker::consumed` holds, per context, a bit per source it
  consumed that is still down.
- **Everything here is in `namespace lumi::input`**, including
  `platform/sdl_input`, so a "binding" here never meets the Vulkan backend's.
  The snippets below drop the prefix; outside `input/` write
  `input::action_frame`, `lumi::input::input_resolve_frame`, and so on.
- **Bindings are sorted by context** at load time (`binding_set::
  context_begin`), so resolution walks each active context's range once.
- **Mouse axes are relative**: deltas times `scale`, not clamped, so
  `look_x` / `look_y` are pixels. The camera's degrees-per-pixel stays a
  camera setting.
- The modifier rule applies to keyboard sources only. A recording frame is
  written field by field (no padding), so its size follows `axis_count`.
- The parser's extra syntax: `*gain` after a control, and bare `ctrl` `alt`
  `shift` `gui` options for required modifiers.

## 1. What shapes the design

| Requirement | Consequence |
|---|---|
| Hardware stays out of game logic | The simulation reads **actions** (`jump`, `move_x`), never keys or buttons. Which control drives an action is data: a bindings file. |
| Deterministic | One trivially copyable `action_frame` per fixed step is the only input the sim sees, and the only thing recorded. Analog values are quantized to `int16` at the boundary. The input layer never measures time. |
| Fast | Fixed-capacity event queue and binding table, one linear pass per frame, bit masks for actions. Nothing allocates after startup. |
| Fast to edit | A new action is an enum value, a name, and a line in the bindings file. Recordings map actions by name, so adding one breaks no replay. |
| Engine rules | `input/` stays in lumi_core with no SDL, so all of it is tested headless. Only `platform/sdl_input` knows SDL. |

What it fixes today:

- `input_state` mixes game input with app and tool input (quit, shader reload,
  free camera, fly keys), and all of it is recorded.
- Keys are hardcoded.
- Blocking is done by hand: the `kept` copy in `app::pump_events` (text
  entry) and the `sim_input` zeroing in `app::run` (free camera).
- Edge consumption needs `input_end_simulation_step` on two copies.

## 2. Where each piece lives

```
SDL events ─► platform/sdl_input ──► device_state + raw_event_queue     (hardware, no actions)
                                          │
              input/ (lumi_core)  ──► input_resolve_frame(bindings, contexts) ──► action_tracker
                                          │                                  │
                                   app_actions (per frame)          input_take_step() ─► action_frame (per step)
                                          │                                                  │
                              camera, app loop, tools                      sim/ systems, recording, replay
```

| Layer | Knows | Never sees |
|---|---|---|
| `platform/sdl_input` | SDL, scancodes, gamepads, focus loss | actions, bindings |
| `input/` | input sources, bindings, contexts, resolution, step slicing | SDL, the world |
| `sim/` | `action_frame` only | devices, bindings, wall-clock time |
| `app/` | which contexts are active, when steps run, record and replay | key codes |
| `editor/` | edits the `binding_set` (rebinding panel) | SDL |

| File | Holds |
|---|---|
| `input/action.hpp` | `game_action`, `game_axis`, `app_action`, `app_axis`, `input_context` + name tables |
| `input/input_source.hpp/.cpp` | `input_device`, `input_source`, the control-name table used by the parser |
| `input/device_state.hpp` | `device_state`, `gamepad_state`, `raw_input_event`, `raw_event_queue` |
| `input/bindings.hpp/.cpp` | `binding`, `binding_set`, parse and serialize |
| `input/action_tracker.hpp/.cpp` | `action_tracker`, `app_actions`, `input_resolve_frame`, `input_take_step` |
| `input/action_frame.hpp` | `action_frame` and the gameplay queries |
| `input/input_recording.hpp/.cpp` | recordings of `action_frame`, mapped by name |
| `platform/sdl_input.hpp/.cpp` | SDL events and polling into `device_state` |
| `assets/input/default.bindings` | the shipped bindings |
| `editor/input_panel.hpp/.cpp` | the **Input** tab (later) |

## 3. Vocabulary

Enum + table kind. Game actions and app actions are separate on purpose: the
sim and recordings only ever deal with `game_action`.

```cpp
// input/action.hpp
// Adding a game_action touches: this enum, GAME_ACTION_NAMES,
// assets/input/default.bindings, and the system that reads it. Nothing else:
// recordings map actions by name (section 9).
enum class game_action : uint32_t { jump, lane_in, lane_out, GAME_ACTION_COUNT };
enum class game_axis   : uint32_t { move_x, GAME_AXIS_COUNT };

// Per frame, never recorded, never seen by sim/.
enum class app_action : uint32_t {
    quit, back /*Esc*/, pause, reload_shaders, toggle_free_camera,
    fly_forward, fly_backward, fly_left, fly_right, fly_up, fly_down, fly_fast,
    mouse_look, APP_ACTION_COUNT
};
enum class app_axis : uint32_t { look_x, look_y, APP_AXIS_COUNT };

// Priority order: a context earlier in the list consumes a source before
// later ones see it (section 6).
enum class input_context : uint32_t {
    app, text_entry, free_camera, gameplay, INPUT_CONTEXT_COUNT
};
```

`static_assert` that each action enum fits in 32 bits of mask.

## 4. Hardware side

```cpp
// input/input_source.hpp: SDL-free identity of a physical control.
enum class input_device : uint8_t {
    keyboard, mouse_button, mouse_axis, gamepad_button, gamepad_axis
};
struct input_source {
    input_device device = input_device::keyboard;
    // keyboard: USB HID usage, numerically equal to SDL_Scancode, so it is
    // layout-independent and stable without including SDL.
    uint16_t code = 0;
};

// input/device_state.hpp: snapshot of every control, refreshed each frame.
struct gamepad_state {
    bool                              connected = false;
    uint32_t                          buttons   = 0;
    std::array<float, PAD_AXIS_COUNT> axes{};  // raw, [-1, 1]
};
struct device_state {
    std::array<uint64_t, 8>                 keys{};  // 512 key bits
    uint32_t                                mouse_buttons = 0;
    float                                   mouse_dx      = 0.0f;
    float                                   mouse_dy      = 0.0f;
    uint8_t                                 modifiers     = 0;  // ctrl/alt/shift/gui
    std::array<gamepad_state, MAX_GAMEPADS> pads{};
};

// Discrete transitions, so a tap shorter than a frame is not lost.
struct raw_input_event {
    input_source source;
    bool         down         = false;
    uint64_t     timestamp_ns = 0;
};
struct raw_event_queue {
    std::array<raw_input_event, 256> events{};
    uint32_t                         count   = 0;
    uint32_t                         dropped = 0;  // overflow is counted, never grown
};
```

`platform/sdl_input` becomes:

```cpp
void input_begin_device_frame(device_state&, raw_event_queue&);  // zero deltas, clear queue
void input_collect_event(device_state&, raw_event_queue&, const SDL_Event&);
void input_sample_devices(device_state&);  // keyboard state, pad axes, hotplug
```

Platform rules:

- **Focus loss and pad disconnect release everything.** They emit
  `down = false` events and zero the state. Without this, keys get stuck.
- **No shaping here.** Platform reports raw values; dead zones and scales
  belong to bindings.

## 5. Bindings

```cpp
// input/bindings.hpp
enum class binding_kind : uint8_t { button, axis };

struct binding {
    input_source  source;
    input_context context    = input_context::gameplay;
    binding_kind  kind       = binding_kind::button;
    uint8_t       target     = 0;     // game_* or app_* index, per context
    uint8_t       modifiers  = 0;     // required ctrl/alt/gui, exact match; shift ignored
    float         scale      = 1.0f;  // axis: -1 for A, +1 for D, or analog gain
    float         dead_zone  = 0.0f;
    float         press_at   = 0.5f;  // analog to button, with hysteresis
    float         release_at = 0.35f;
};

struct binding_set {
    std::array<binding, MAX_BINDINGS> bindings{};  // flat, iterated linearly
    uint32_t                          count = 0;
};

// Load time only. Bad lines are logged and skipped.
[[nodiscard]] bool        parse_bindings(std::string_view text, binding_set& out);
[[nodiscard]] std::string serialize_bindings(const binding_set& set);
```

The shipped file is `assets/input/default.bindings`. An optional user override
sits in SDL's pref path. In the override, an action line replaces that
action's bindings in that context.

```ini
[app]
quit           = key:Escape
pause          = key:Space, pad:start
reload_shaders = key:Y

[free_camera]
fly_forward = key:W
fly_left    = key:A
look_x      = mouse:x*0.15

[gameplay]
move_x  = -key:A, +key:D, -key:Left, +key:Right, pad:leftx dead_zone=0.2
jump    = key:W, key:Up, pad:south
lane_in = key:S, pad:dpad_down, -pad:lefty press_at=0.6
```

The section names a context, and each action name is looked up in that
context's table. The control-name table lives in `input/`, not SDL, so the
parser can be tested.

**Modifier rule.** Ctrl, Alt and Gui must match exactly. That is why Ctrl+S
saves the scene without walking the player. Shift is ignored unless a binding
asks for it, because Shift is itself a bindable control (`fly_fast`).

## 6. Resolution: device state to actions, per frame

```cpp
// input/action_tracker.hpp
struct action_tracker {
    uint32_t                           game_held        = 0;
    uint32_t                           pending_pressed  = 0;
    uint32_t                           pending_released = 0;
    std::array<float, GAME_AXIS_COUNT> game_axes{};
    std::array<uint64_t, 8>            blocked_keys{};    // sticky consume
    std::array<uint8_t, MAX_BINDINGS>  analog_latched{};  // hysteresis state
};

struct app_actions {
    uint32_t                          held    = 0;
    uint32_t                          pressed = 0;
    std::array<float, APP_AXIS_COUNT> axes{};
};

app_actions input_resolve_frame(action_tracker& tracker, const binding_set& bindings,
                                const device_state& devices,
                                const raw_event_queue& events,
                                uint32_t active_context_mask);
```

The algorithm is one linear pass over the bindings, visiting contexts in
priority order:

1. A binding is skipped if its context is inactive or its source is already
   consumed.
2. **Consumption.** An active context that binds a source consumes it for
   every lower context. `text_entry` binds nothing and consumes the whole
   keyboard, which replaces the `kept` copy in `pump_events`. Free-camera WASD
   consumes those keys, which replaces the `sim_input` zeroing in `run`.
3. **Sticky consume.** A consumed source stays blocked for lower contexts
   until it is released. Otherwise, leaving the free camera with D held makes
   the player walk on a phantom press. The same applies when an ImGui text
   field loses focus.
4. **Button actions.** `held` is true if any bound source is down, or an
   analog source is past its hysteresis threshold. `pressed` is an OR of the
   action's down-events this frame plus analog upward crossings. Events catch
   taps where the key went down and up within one frame; comparing snapshots
   would miss them.
5. **Axis actions.** Each digital contribution adds its `scale`, so A+D
   cancels as it does today. An analog contribution gets its dead zone, a
   rescale to [0, 1], then `scale`. The sum is clamped to [-1, 1].
6. Game edges are **ORed into `pending_*`**. They are not handed to the sim
   yet (section 7).

Cost: at most `MAX_BINDINGS` (128) entries, a few bit operations each, no
allocation.

## 7. Step slicing: frame to `action_frame`, per step

```cpp
// input/action_frame.hpp
// What one fixed step sees. Data packet, trivially copyable: the unit of
// recording and, later, of netcode.
struct action_frame {
    uint32_t                             held     = 0;  // bit per game_action
    uint32_t                             pressed  = 0;  // went down since the previous step
    uint32_t                             released = 0;
    std::array<int16_t, GAME_AXIS_COUNT> axes{};        // quantized, [-32767, 32767]
};

action_frame input_take_step(action_tracker& tracker);       // hands out pending edges, clears them
void         input_discard_pending(action_tracker& tracker); // pause, edit mode

// Gameplay queries: free functions, constexpr, no state.
bool  action_held(const action_frame& frame, game_action action);
bool  action_pressed(const action_frame& frame, game_action action);
bool  action_released(const action_frame& frame, game_action action);
float action_axis(const action_frame& frame, game_axis axis);  // dequantized
```

| The frame runs… | Result |
|---|---|
| 0 steps | edges stay pending |
| 1 step | that step gets them |
| N steps | the first step gets the edges; all N share `held` and the axes |

This is the rule `input_end_simulation_step` applies today, kept in one place
and on one object. A tap that went down and up before any step ran arrives as
`pressed` and `released` with `held` false; gameplay still sees the press.

`step_context` carries `const action_frame& actions` instead of
`input_state`. The step loop in `app::run` becomes:

```cpp
const lumi::action_frame step_actions =
    replay.empty()                  ? lumi::input_take_step(m_tracker)
    : replay_cursor < replay.size() ? replay[replay_cursor++]
                                    : lumi::action_frame{};
if (recording_on)
    recording.push_back(step_actions);
lumi::simulate(m_world, step_actions, FIXED_DELTA_SECONDS, &step_timings);
```

And `player_control_system` reads:

```cpp
const float move_axis = action_axis(step.actions, game_axis::move_x);
if (action_pressed(step.actions, game_action::jump) && state.grounded) { ... }
```

**Possible upgrade.** Events already carry timestamps. Draining the queue per
step by timestamp, instead of per frame, puts each press in the step whose
time window contains it, which makes low frame rates feel better. The
interface does not change.

## 8. App wiring

```cpp
void app::pump_events()
{
    lumi::input_begin_device_frame(m_devices, m_events);
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        m_overlay.process_event(event);
        lumi::input_collect_event(m_devices, m_events, event);
    }
    lumi::input_sample_devices(m_devices);

    uint32_t contexts = context_bit(input_context::app);
    if (m_overlay.wants_text_input())
        contexts |= context_bit(input_context::text_entry);
    if (lumi::camera_captures_input(m_renderer.view_camera()))
        contexts |= context_bit(input_context::free_camera);
    if (m_play_mode.running())
        contexts |= context_bit(input_context::gameplay);

    m_app_actions = lumi::input_resolve_frame(m_tracker, m_bindings, m_devices,
                                              m_events, contexts);
    ...
}
```

- The camera and renderer take `app_actions` instead of `input_state`.
- Pause and edit mode call `input_discard_pending`, so a jump pressed while
  paused does not fire on resume.
- Editor shortcuts (Ctrl+S, T/R/G, F1-F5) stay in ImGui. They are UI, not
  actions, and the modifier rule keeps them from also firing game bindings.
- `m_bindings` is loaded once at startup from the default file plus the user
  override. A missing default file fails init (exit code 1), like a shader
  that fails to compile.

## 9. Determinism

1. **The sim reads only `action_frame` and `delta_seconds`.** No bindings,
   no devices, no clock.
2. **Quantize at the boundary.** Axes become `int16` before the sim sees
   them. The recorded integers are the truth, so gamepad float noise cannot
   reach a replay.
3. **The input layer never measures time.** Jump buffering, coyote time and
   hold-to-charge are gameplay state: they live in components and count
   steps. That keeps them in world snapshots (undo, `hash_world`) and in
   replays. Input reports per-step facts only.
4. **App actions are never recorded.** A replay cannot toggle the free camera
   or reload shaders.
5. **Recordings store `action_frame`s and map actions by name.** File layout:

   ```
   "LUMIACTN"            8-byte tag
   uint32 version
   uint32 action_count, axis_count
   names                 action_count + axis_count NUL-terminated strings
   uint32 step_count
   frames                step_count x action_frame
   ```

   The loader remaps file bit `i` to the current enum by name. Unknown names
   are dropped with a warning; missing ones stay zero. Adding lane actions
   then needs no version bump and breaks no golden replay, which settles the
   Phase 2 item "recording format version bump".
   `scripts/make_input_recording.py` writes names too, so it no longer
   mirrors a byte layout by hand.

## 10. Rebinding (later)

An **Input** tab in `app::draw_tools`:

- lists each context's actions with their bindings;
- offers **Listen**: the next `raw_input_event` with `down` becomes the new
  source;
- writes the user override with `serialize_bindings`.

Bindings change only between frames, so the hot path needs no locking or
rebuilding.

## 11. Not now

- **Local multiplayer.** `action_frame` becomes
  `std::array<action_frame, MAX_PLAYERS>`, bindings gain a player index, pads
  get assigned to players. Today player 1 reads every pad.
- **Rollback or netcode** (open decision 2 in `ENGINE_PLAN.md`):
  `action_frame` is already the packet you would send per step.

## 12. Tests

Headless, in `tests/test_input.cpp`:

- A and D held together cancel; one alone gives -1 or +1.
- An analog stick plus a dead zone gives the expected axis value.
- Hysteresis does not chatter between 0.45 and 0.55.
- A tap within one frame still sets `pressed`.
- A press during a 0-step frame is seen by the next step; a 2-step frame
  shows it to the first step only.
- `text_entry` swallows game keys but not `quit`.
- Sticky consume: leaving `free_camera` with a key held produces no press.
- Ctrl+W fires no `jump`.
- Bindings parse, serialize, and parse again to the same set.
- A recording saved with N actions loads under N+1 actions.
- `tests/test_allocations.cpp` covers `input_resolve_frame` and
  `input_take_step`.

## 13. Migration order

Each step keeps `scripts/check.ps1` green:

1. Add `action_frame` and the tracker next to `input_state`, building
   `action_frame` from `input_state`.
2. Switch `step_context` and the systems to `action_frame`.
3. Switch recordings to the named format and re-save the golden replays once.
4. Move `platform/sdl_input` to `device_state` and load bindings from the
   file.
5. Delete `input_state` and `input/input.hpp`.

Then add to `docs/recipes.md`, under **Add a game action**:

1. Add the enum value and its name in `input/action.hpp`.
2. Add a line in `assets/input/default.bindings`.
3. Read it with `action_pressed` / `action_held` / `action_axis` in a system,
   and add a test.
