#include "app/app.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "app/demo_level.hpp"
#include "input/input_recording.hpp"
#include "platform/platform.hpp"
#include "platform/sdl_input.hpp"
#include "sim/extract_render_list.hpp"
#include "sim/schedule.hpp"

namespace {

// The simulation always advances in steps of this size, never in whatever time
// the last frame happened to take. Gameplay then behaves identically on every
// machine: integration error scales with the step, so a variable step makes
// jump height, acceleration and fall speed depend on the display rate.
constexpr float FIXED_DELTA_SECONDS = 1.0f / 60.0f;

// Upper bound on the real time one frame may contribute. A breakpoint, a window
// drag or a display sleep can stall the process for seconds; without this the
// next frame would try to simulate all of it and objects would jump far enough
// to pass straight through geometry.
constexpr float MAX_FRAME_SECONDS = 0.25f;

// Cap on simulation steps per frame. If the machine cannot keep up, the
// simulation is allowed to fall behind real time rather than queueing ever more
// work into each frame, which would make the next frame slower still.
constexpr int MAX_STEPS_PER_FRAME = 5;

// How much the scene may draw in one frame. The renderer's per-frame buffers
// are sized from this, so it is the one place to raise when a busier level
// starts logging dropped draws.
constexpr lumi::frame_config FRAME_CONFIG{};

// Sum of every static mesh's vertex/index counts. The level loads none today -
// boxes use render_resources' built-in cube - but a mesh added to the level
// must be counted here, or it will not fit the arena.
constexpr uint32_t MESH_VERTEX_CAPACITY = 0;
constexpr uint32_t MESH_INDEX_CAPACITY  = 0;

// Steps --record reserves room for when no --frames limit says how many to
// expect: ten minutes at 60 Hz, so a normal session never reallocates.
constexpr size_t DEFAULT_RECORDING_STEPS = 60 * 60 * 10;

// Real seconds since the previous frame, and the new timestamp to compare
// against next time. Reading the clock once per frame and passing the elapsed
// time down keeps simulation and rendering agreed on how much time passed.
[[nodiscard]] float get_frame_delta_seconds(uint64_t& previous_ticks)
{
    const uint64_t now     = lumi::get_ticks_ms();
    const uint64_t elapsed = now - previous_ticks;
    previous_ticks         = now;
    return static_cast<float>(elapsed) / 1000.0f;
}

using bench_clock = std::chrono::steady_clock;

double seconds_between(bench_clock::time_point start,
                       bench_clock::time_point end)
{
    return std::chrono::duration<double>(end - start).count();
}

// Wall time accumulated by --bench, averaged and printed when the run ends.
struct bench_totals {
    lumi::sim_timings sim{};
    double            extract_seconds = 0.0;
    double            render_seconds  = 0.0;
    double            frame_seconds   = 0.0;
};

// Prints one JSON object on one line on stdout, so a script can parse it
// without caring about the log lines around it (those go to stderr).
void print_bench(const bench_totals& bench, uint32_t frames)
{
    const double to_ms = 1000.0 / frames;
    std::printf(
        "{\"frames\":%u,\"steps\":%llu,\"frame_ms\":%.4f,"
        "\"extract_ms\":%.4f,\"render_ms\":%.4f,"
        "\"system_ms_per_step\":{",
        frames, static_cast<unsigned long long>(bench.sim.steps),
        bench.frame_seconds * to_ms, bench.extract_seconds * to_ms,
        bench.render_seconds * to_ms);
    const auto   schedule = lumi::sim_schedule();
    const double per_step = bench.sim.steps > 0
                                ? 1000.0 / static_cast<double>(bench.sim.steps)
                                : 0.0;
    for (size_t i = 0; i < schedule.size(); ++i)
        std::printf("%s\"%s\":%.5f", i > 0 ? "," : "", schedule[i].name,
                    bench.sim.seconds[i] * per_step);
    std::printf("}}\n");
    std::fflush(stdout);
}

}  // namespace

std::optional<app> app::create(const app_options& options)
{
    // Each step below needs the ones before it. An early return destroys
    // whatever was already built, in reverse order, which is the whole
    // shutdown sequence.
    lumi::window_config window;
    window.hidden = options.hidden;
    std::optional<lumi::sdl_backend> backend =
        lumi::sdl_backend::create(window);
    if (!backend)
        return std::nullopt;

    std::optional<lumi::imgui_overlay> overlay =
        lumi::imgui_overlay::create(*backend);
    if (!overlay)
        return std::nullopt;

    std::optional<lumi::renderer> renderer =
        lumi::renderer::create(*backend, FRAME_CONFIG);
    if (!renderer)
        return std::nullopt;

    std::optional<lumi::render_resources> resources =
        lumi::render_resources::create(*backend, MESH_VERTEX_CAPACITY,
                                       MESH_INDEX_CAPACITY);
    if (!resources)
        return std::nullopt;

    // The level itself: entities instead of fields the renderer reads
    // directly. The renderer only finds out about it through
    // extract_render_list.
    lumi::assets asset_store;
    lumi::world  world;
    lumi::spawn_demo_level(world, asset_store);

    SDL_Log("Using GPU driver: %s", backend->get_device_driver());
    return app(options, std::move(*backend), std::move(*overlay),
               std::move(asset_store), std::move(*resources),
               std::move(*renderer), std::move(world));
}

app::app(const app_options& options, lumi::sdl_backend&& backend,
         lumi::imgui_overlay&& overlay, lumi::assets&& asset_store,
         lumi::render_resources&& resources, lumi::renderer&& renderer,
         lumi::world&& world)
    : m_options(options),
      m_backend(std::move(backend)),
      m_overlay(std::move(overlay)),
      m_assets(std::move(asset_store)),
      m_resources(std::move(resources)),
      m_renderer(std::move(renderer)),
      m_world(std::move(world))
{}

void app::pump_events()
{
    lumi::input_begin_frame(m_input);

    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        m_overlay.process_event(event);
        lumi::input_handle_event(m_input, event);
    }

    lumi::input_update_keyboard_state(m_input);

    if (m_input.quit_requested || m_input.escape_pressed)
        m_running = false;

    // Between the event pump and the draw, so no command buffer is being
    // recorded when a pipeline is swapped.
    if (m_input.reload_shaders_pressed)
        m_renderer.reload_shaders(m_backend);

    // Toggled here, before the step loop, so the same frame that enters
    // free-fly mode also stops feeding WASD/space to the player - those keys
    // fly the camera instead once free_mode is on.
    if (m_input.free_camera_toggled) {
        lumi::camera& cam = m_renderer.view_camera();
        cam.free_mode     = !cam.free_mode;
        m_backend.set_relative_mouse_mode(cam.free_mode);
    }
}

int app::run()
{
    // --replay: the simulation reads these instead of the keyboard, one per
    // step, and falls back to no input once they run out.
    std::vector<lumi::input_state> replay;
    if (!m_options.replay_path.empty() &&
        !lumi::load_input_recording(m_options.replay_path, replay)) {
        SDL_Log("Could not read input recording '%s'",
                m_options.replay_path.c_str());
        return 1;
    }
    size_t replay_cursor = 0;

    // --record: every step's input, written out when the run ends. Reserved
    // up front so recording does not reallocate mid-run.
    const bool recording_on = !m_options.record_path.empty();
    std::vector<lumi::input_state> recording;
    if (recording_on)
        recording.reserve(m_options.frame_limit > 0
                              ? m_options.frame_limit * MAX_STEPS_PER_FRAME
                              : DEFAULT_RECORDING_STEPS);

    bench_totals bench;
    uint32_t     frames    = 0;
    int          exit_code = 0;

    uint64_t previous_ticks = lumi::get_ticks_ms();

    // Real time observed but not yet simulated. Whatever is left over after the
    // step loop says how far the current frame falls between two steps.
    float accumulator = 0.0f;

    while (m_running) {
        const auto frame_start = bench_clock::now();
        ++frames;
        const bool last_frame =
            m_options.frame_limit > 0 && frames >= m_options.frame_limit;

        // --fixed-frame ignores the clock entirely: every frame is exactly one
        // step, so a run is identical however fast the machine is.
        const float measured_seconds = std::min(
            get_frame_delta_seconds(previous_ticks), MAX_FRAME_SECONDS);
        const float frame_delta_seconds =
            m_options.fixed_frame ? FIXED_DELTA_SECONDS : measured_seconds;
        accumulator += frame_delta_seconds;

        pump_events();

        // A copy rather than editing m_input directly: the free camera still
        // needs move_left/move_right (it doubles them as strafe) and the real
        // jump_pressed edge must still be consumed below so a press made while
        // flying doesn't carry over into normal mode later.
        lumi::input_state sim_input = m_input;
        if (m_renderer.view_camera().free_mode) {
            sim_input.move_left    = false;
            sim_input.move_right   = false;
            sim_input.jump_pressed = false;
        }

        int steps = 0;
        while (accumulator >= FIXED_DELTA_SECONDS &&
               steps < MAX_STEPS_PER_FRAME) {
            const lumi::input_state& step_input =
                replay.empty()                  ? sim_input
                : replay_cursor < replay.size() ? replay[replay_cursor++]
                                                : lumi::input_state{};
            if (recording_on)
                recording.push_back(step_input);

            lumi::simulate(m_world, step_input, FIXED_DELTA_SECONDS,
                           m_options.bench ? &bench.sim : nullptr);
            // Consumed here rather than per frame so a press is seen by exactly
            // one step: the first one to run after it arrived. Cleared on the
            // copy too, or a frame running two steps would show both the press.
            lumi::input_end_simulation_step(m_input);
            lumi::input_end_simulation_step(sim_input);
            accumulator -= FIXED_DELTA_SECONDS;
            ++steps;
        }

        // Reached only when the step cap was hit. Discard the backlog that could
        // not be simulated, so the accumulator cannot grow without bound and
        // alpha below stays within [0, 1).
        if (accumulator >= FIXED_DELTA_SECONDS)
            accumulator = std::fmod(accumulator, FIXED_DELTA_SECONDS);

        // The frame's draw data, built from the world rather than by the
        // renderer: it owns no game logic, so anything that can fill a
        // render_list can be drawn by it. `alpha` interpolates between the last
        // two simulation steps, making motion smooth when the display rate is
        // not a multiple of the fixed step.
        const float alpha         = accumulator / FIXED_DELTA_SECONDS;
        const auto  extract_start = bench_clock::now();
        lumi::extract_render_list(m_world.registry, m_world.bounds,
                                  m_world.ambient, alpha, m_render_list);

        m_renderer.begin_frame(m_backend, m_overlay, m_render_list.focus,
                               m_input, frame_delta_seconds);

        // After the camera is placed, so the gizmo lines up with this frame.
        // Lighting is extracted again afterwards to pick up the editor's
        // changes in this same frame.
        m_light_editor.draw(m_world, m_renderer.view_camera());
        lumi::extract_lighting(m_world.registry, m_world.ambient, alpha,
                               m_render_list);

        const auto render_start = bench_clock::now();
        bench.extract_seconds += seconds_between(extract_start, render_start);

        const std::string* screenshot =
            last_frame && !m_options.screenshot_path.empty()
                ? &m_options.screenshot_path
                : nullptr;
        if (!m_renderer.draw(m_backend, m_overlay, m_resources, m_assets,
                             m_render_list, screenshot))
            exit_code = 2;

        const auto frame_end = bench_clock::now();
        bench.render_seconds += seconds_between(render_start, frame_end);
        bench.frame_seconds += seconds_between(frame_start, frame_end);

        if (last_frame)
            m_running = false;
    }

    if (recording_on) {
        if (lumi::save_input_recording(m_options.record_path, recording)) {
            SDL_Log("Recorded %zu steps to '%s'", recording.size(),
                    m_options.record_path.c_str());
        } else {
            SDL_Log("Could not write input recording '%s'",
                    m_options.record_path.c_str());
            exit_code = 3;
        }
    }

    if (m_options.bench && frames > 0)
        print_bench(bench, frames);

    return exit_code;
}
