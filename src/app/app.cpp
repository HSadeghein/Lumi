#include "app/app.hpp"

#include <algorithm>
#include <cmath>
#include <string>

#include "render/renderer.hpp"

namespace {

// The simulation always advances in steps of this size, never in whatever time
// the last frame happened to take. Gameplay then behaves identically on every
// machine: integration error scales with the step, so a variable step makes
// jump height, acceleration and fall speed depend on the display rate.
constexpr float kFixedDeltaSeconds = 1.0f / 60.0f;

// Upper bound on the real time one frame may contribute. A breakpoint, a window
// drag or a display sleep can stall the process for seconds; without this the
// next frame would try to simulate all of it and objects would jump far enough
// to pass straight through geometry.
constexpr float kMaxFrameSeconds = 0.25f;

// Cap on simulation steps per frame. If the machine cannot keep up, the
// simulation is allowed to fall behind real time rather than queueing ever more
// work into each frame, which would make the next frame slower still.
constexpr int kMaxStepsPerFrame = 5;

float get_frame_delta_seconds(Uint64& previous_ticks)
{
    const uint64_t current_ticks = lumi::sdl_backend::get_ticks();
    const float    delta =
        static_cast<float>(current_ticks - previous_ticks) / 1000.0f;
    previous_ticks = current_ticks;
    return delta > 0.0f ? std::clamp(delta, 0.0f, kMaxFrameSeconds) : 0.016f;
}

// Blends two simulation states for display only. The result is a position that
// never existed in the simulation: it sits between the last two steps, which is
// what keeps motion smooth when the display rate is not a multiple of the
// simulation rate. Never fed back into the simulation.
game_state lerp_game_state(const game_state& previous,
                           const game_state& current, float alpha)
{
    game_state view = current;
    view.player.x = std::lerp(previous.player.x, current.player.x, alpha);
    view.player.y = std::lerp(previous.player.y, current.player.y, alpha);
    view.player.z = std::lerp(previous.player.z, current.player.z, alpha);
    return view;
}

}  // namespace

bool app_init(app_state& app)
{
    lumi::backend::backend_context context;
    context.window_title  = "SDL3 Platformer";
    context.window_width  = static_cast<uint32_t>(app.window_width);
    context.window_height = static_cast<uint32_t>(app.window_height);

    if (!app.backend.init(context))
        return false;

    if (!lumi::renderer_init(app.backend, app.render_state)) {
        SDL_Log("renderer_init failed");
        return false;
    }

    // render_resources acquires the GPU device here; destructor releases all handles.
    app.resources = std::make_unique<lumi::render_resources>(app.backend);

    // Resolved against the executable's directory rather than the working
    // directory, since CMake stages art/ next to the binary and the game may be
    // launched from anywhere. A missing model is not fatal — the renderer draws
    // the player as a box instead.
    const std::string player_mesh_path =
        lumi::sdl_backend::get_base_path() + "art/meshes/Cube.glb";
    if (!app.assets.load_mesh(lumi::kPlayerMeshName, player_mesh_path)) {
        SDL_Log("Could not load player mesh '%s'; falling back to a box",
                player_mesh_path.c_str());
    }

    game_init(app.game);
    SDL_Log("Using GPU driver: %s", app.backend.get_device_driver());
    return true;
}

void app_run(app_state& app)
{
    Uint64 previous_ticks = lumi::sdl_backend::get_ticks();

    // Real time observed but not yet simulated. Whatever is left over after the
    // step loop says how far the current frame falls between two steps.
    float accumulator = 0.0f;

    // The state before the most recent step, kept solely so rendering can
    // interpolate. The simulation never reads it.
    game_state previous_game = app.game;

    while (app.running) {
        accumulator +=
            std::min(get_frame_delta_seconds(previous_ticks), kMaxFrameSeconds);

        lumi::input_begin_frame(app.input);

        SDL_Event event;
        while (app.backend.poll_event(event))
            lumi::input_handle_event(app.input, event);

        lumi::input_update_keyboard_state(app.input, app.backend);

        if (app.input.quit_requested || app.input.escape_pressed)
            app.running = false;

        int steps = 0;
        while (accumulator >= kFixedDeltaSeconds && steps < kMaxStepsPerFrame) {
            previous_game = app.game;
            game_update(app.game, app.input, kFixedDeltaSeconds);
            // Consumed here rather than per frame so a press is seen by exactly
            // one step: the first one to run after it arrived.
            lumi::input_end_simulation_step(app.input);
            accumulator -= kFixedDeltaSeconds;
            ++steps;
        }

        // Reached only when the step cap was hit. Discard the backlog that could
        // not be simulated, so the accumulator cannot grow without bound and
        // alpha below stays within [0, 1).
        if (accumulator >= kFixedDeltaSeconds)
            accumulator = std::fmod(accumulator, kFixedDeltaSeconds);

        const float      alpha = accumulator / kFixedDeltaSeconds;
        const game_state view  = lerp_game_state(previous_game, app.game, alpha);

        lumi::renderer_draw_game(app.backend, app.render_state, *app.resources,
                                 app.assets, view);
    }
}

void app_shutdown(app_state& app)
{
    // Destroy all GPU texture/shader handles before the device is destroyed.
    app.resources.reset();

    lumi::renderer_shutdown(app.backend, app.render_state);

    app.backend.shutdown();
}
