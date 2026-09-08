#include "app/app.hpp"

#include <algorithm>
#include <cmath>
#include <string>

#include "render/imgui_overlay.hpp"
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

    if (!lumi::imgui_overlay_init(app.backend)) {
        SDL_Log("imgui_overlay_init failed");
        return false;
    }

    if (!lumi::renderer_init(app.backend, app.render_state)) {
        SDL_Log("renderer_init failed");
        return false;
    }

    // Loaded before render_resources so its vertex/index buffers can be sized
    // to exactly what this static, level-load-time content needs, rather than
    // a guessed capacity. Resolved against the executable's directory rather
    // than the working directory, since CMake stages art/ next to the binary
    // and the game may be launched from anywhere. A missing model is not
    // fatal — the renderer draws the player as a box instead.
    const std::string player_mesh_path =
        lumi::sdl_backend::get_base_path() + "art/meshes/Cube.glb";
    app.render_state.player_mesh_handle =
        app.assets.load_mesh(lumi::kPlayerMeshName, player_mesh_path);
    if (app.render_state.player_mesh_handle == lumi::INVALID_HANDLE) {
        SDL_Log("Could not load player mesh '%s'; falling back to a box",
                player_mesh_path.c_str());
    }

    // Sum of every static mesh's vertex/index counts — just the player mesh
    // today. A mesh loaded later that was not accounted for here belongs
    // behind a separate, dynamically-sized path rather than this arena.
    uint32_t vertex_capacity = 0;
    uint32_t index_capacity  = 0;
    if (const lumi::mesh_data* player_mesh_data =
            app.assets.get_mesh(app.render_state.player_mesh_handle)) {
        vertex_capacity += static_cast<uint32_t>(player_mesh_data->vertices().size());
        index_capacity  += static_cast<uint32_t>(player_mesh_data->indices().size());
    }

    // render_resources acquires the GPU device here; destructor releases all handles.
    app.resources = std::make_unique<lumi::render_resources>(
        app.backend, vertex_capacity, index_capacity);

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
        const float frame_delta_seconds =
            std::min(get_frame_delta_seconds(previous_ticks), kMaxFrameSeconds);
        accumulator += frame_delta_seconds;

        lumi::input_begin_frame(app.input);

        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            lumi::imgui_overlay_process_event(event);
            lumi::input_handle_event(app.input, event);
        }

        lumi::input_update_keyboard_state(app.input);

        if (app.input.quit_requested || app.input.escape_pressed)
            app.running = false;

        // Between the event pump and the draw, so no command buffer is being
        // recorded when a pipeline is swapped.
        if (app.input.reload_shaders_pressed)
            lumi::renderer_reload_shaders(app.backend, app.render_state);

        // Toggled here, before the step loop, so the same frame that enters
        // free-fly mode also stops feeding WASD/space to the player - those
        // keys fly the camera instead once free_mode is on.
        if (app.input.free_camera_toggled) {
            app.render_state.camera.free_mode = !app.render_state.camera.free_mode;
            app.backend.set_relative_mouse_mode(app.render_state.camera.free_mode);
        }

        // A copy rather than editing app.input directly: the free camera still
        // needs move_left/move_right (it doubles them as strafe) and the real
        // jump_pressed edge must still be consumed below so a press made while
        // flying doesn't carry over into normal mode later.
        lumi::input_state sim_input = app.input;
        if (app.render_state.camera.free_mode) {
            sim_input.move_left    = false;
            sim_input.move_right   = false;
            sim_input.jump_pressed = false;
        }

        int steps = 0;
        while (accumulator >= kFixedDeltaSeconds && steps < kMaxStepsPerFrame) {
            previous_game = app.game;
            game_update(app.game, sim_input, kFixedDeltaSeconds);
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
                                 app.assets, view, app.input,
                                 frame_delta_seconds);
    }
}

void app_shutdown(app_state& app)
{
    // Destroy all GPU texture/shader handles before the device is destroyed.
    app.resources.reset();

    lumi::renderer_shutdown(app.backend, app.render_state);
    lumi::imgui_overlay_shutdown();

    app.backend.shutdown();
}
