#include "app/app.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "app/demo_level.hpp"
#include "core/log.hpp"
#include "input/input_recording.hpp"
#include "platform/platform.hpp"
#include "platform/sdl_input.hpp"
#include "sim/extract_render_list.hpp"
#include "sim/prefab_io.hpp"
#include "sim/scene_io.hpp"
#include "sim/schedule.hpp"
#include "sim/systems.hpp"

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

// Lays this frame's system timings out as CPU zones under Simulate, one
// after another from where it began, each the length of all its steps
// together. Not where each step really ran - the steps interleave - but the
// right length, which is what the profiler compares.
void add_system_zones(lumi::profiler& prof, const lumi::sim_timings& timings,
                      double simulate_begin_ms)
{
    const auto schedule = lumi::sim_schedule();
    double     at       = simulate_begin_ms;
    for (size_t i = 0; i < schedule.size(); ++i) {
        const double ms = timings.seconds[i] * 1000.0;
        prof.add_zone(schedule[i].name, 1, at, at + ms);
        at += ms;
    }
}

// Prints one JSON object on one line on stdout, so a script can parse it
// without caring about the log lines around it (those go to stderr). GPU
// pass times are averages over the profiler's history - the run's last
// PROFILER_HISTORY frames.
void print_bench(const bench_totals& bench, uint32_t frames,
                 const lumi::profiler& prof)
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
    std::printf(
        "},\"gpu_frame_ms\":%.4f,\"gpu_ms\":{",
        prof.frame_stats(lumi::profiler_timeline::gpu, lumi::PROFILER_HISTORY)
            .average);
    bool first = true;
    for (uint32_t t = 0; t < prof.track_count(); ++t) {
        const lumi::profiler_track& track = prof.track(t);
        if (track.timeline != lumi::profiler_timeline::gpu)
            continue;
        std::printf("%s\"%s\":%.4f", first ? "" : ",", track.name,
                    prof.track_stats(t, lumi::PROFILER_HISTORY).average);
        first = false;
    }
    std::printf("}}\n");
    std::fflush(stdout);
}

// Where the snap palettes live, relative to the executable (CMake stages art/
// next to it). Every .hex file in it is loaded, named after the file.
constexpr const char* PALETTE_DIR = "art/palettes";

// Loads every palette in PALETTE_DIR into `asset_store`, sorted by name so
// the overlay lists them, and hands them out, in the same order every run.
void load_palettes(lumi::assets& asset_store)
{
    const std::filesystem::path dir =
        std::filesystem::path(lumi::get_base_path()) / PALETTE_DIR;

    std::vector<std::filesystem::path> files;
    std::error_code                    error;
    for (const auto& entry : std::filesystem::directory_iterator(dir, error))
        if (entry.path().extension() == ".hex")
            files.push_back(entry.path());
    std::sort(files.begin(), files.end());

    for (const std::filesystem::path& file : files)
        asset_store.load_palette(file.stem().string(), file.string());
    lumi::log_info("Loaded {} palette(s) from '{}'",
                   asset_store.palette_count(), dir.string().c_str());
}

// Applies the --tonemap/--look/--exposure/--palette choices. Returns false
// (after logging) when the named palette was not loaded.
bool apply_tonemap_options(const app_options&      options,
                           const lumi::assets&     asset_store,
                           lumi::tonemap_settings& settings)
{
    if (options.tonemap)
        settings.op = *options.tonemap;
    if (options.look)
        settings.look = *options.look;
    if (options.exposure_ev)
        settings.exposure_ev = *options.exposure_ev;

    if (!options.palette.empty()) {
        settings.palette = asset_store.find_palette(options.palette);
        if (!settings.palette.valid()) {
            lumi::log_warn("No palette '{}' in {}", options.palette.c_str(),
                           PALETTE_DIR);
            return false;
        }
        settings.palette_snap = true;
    } else if (asset_store.palette_count() > 0) {
        // Preselected, so switching snapping on in the overlay has a palette.
        settings.palette = lumi::palette_handle{0};
    }
    return true;
}

// Copies each particle effect's emission - the part the fixed-step
// simulation runs - into the world, which cannot see the asset store. Cheap
// enough to redo on every edit.
void sync_particle_emissions(lumi::world& w, const lumi::assets& asset_store)
{
    const size_t count = std::min<size_t>(asset_store.particle_effect_count(),
                                          lumi::MAX_PARTICLE_EFFECTS);
    for (size_t i = 0; i < count; ++i)
        w.particle_emissions[i] =
            asset_store.get_particle_effect({static_cast<uint32_t>(i)})
                ->emission;
}

// The scene file --scene names: a path to a .scene file as given, else a
// name in the scene directory.
[[nodiscard]] std::filesystem::path scene_file(const std::string& name)
{
    std::filesystem::path path(name);
    if (path.extension() == lumi::SCENE_EXTENSION)
        return path;
    return std::filesystem::path(lumi::get_scene_dir()) /
           (name + std::string(lumi::SCENE_EXTENSION));
}

// An interactive session opens in Edit, like Unity. Unattended runs (a frame
// limit or a replay) exist to watch the game, so they start playing unless
// --edit asks otherwise.
[[nodiscard]] bool starts_in_edit_mode(const app_options& options)
{
    return options.edit ||
           (options.frame_limit == 0 && options.replay_path.empty());
}

// The shipped bindings plus the player's override, if there is one. A missing
// or broken default file fails startup, like a shader that does not compile.
std::optional<lumi::input::binding_set> load_bindings()
{
    lumi::input::binding_set bindings;
    const std::string        default_path =
        (std::filesystem::path(lumi::get_input_dir()) / "default.bindings")
            .string();
    if (!lumi::input::load_bindings_file(default_path, bindings)) {
        lumi::log_error("Could not load input bindings '{}'",
                        default_path.c_str());
        return std::nullopt;
    }

    const std::string user_path = lumi::get_user_bindings_path();
    std::error_code   error;
    if (!user_path.empty() && std::filesystem::exists(user_path, error)) {
        lumi::input::binding_set overrides;
        if (!lumi::input::load_bindings_file(user_path, overrides))
            lumi::log_warn(
                "Input override '{}' has errors; its good lines apply",
                user_path.c_str());
        lumi::input::apply_binding_overrides(bindings, overrides);
        lumi::log_info("Input override: {}", user_path.c_str());
    }
    return bindings;
}

}  // namespace

std::optional<app> app::create(const app_options& options)
{
    // Each step below needs the ones before it. An early return destroys
    // whatever was already built, in reverse order, which is the whole
    // shutdown sequence.
    lumi::window_config window;
    window.hidden   = options.hidden;
    window.validate = options.validate;
    window.present  = options.present;
    std::optional<lumi::vulkan_backend> backend =
        lumi::vulkan_backend::create(window);
    if (!backend)
        return std::nullopt;

    const std::optional<lumi::input::binding_set> bindings = load_bindings();
    if (!bindings)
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
    lumi::load_demo_content(world, asset_store);
    // Every prefab file too, so a scene can name them and the editor can
    // place them.
    lumi::prefab_asset_names names{asset_store.texture_names(),
                                   asset_store.mesh_names(),
                                   asset_store.particle_effect_names(),
                                   {}};
    const size_t             prefab_count =
        lumi::load_prefab_folder(world.prefabs, lumi::get_prefab_dir(), names);
    lumi::log_info("Loaded {} prefab(s) from '{}'", prefab_count,
                   lumi::get_prefab_dir().c_str());
    names.prefabs = world.prefabs.names;

    std::filesystem::path scene_path;
    if (options.scene.empty()) {
        lumi::spawn_demo_level(world, asset_store);
    } else {
        scene_path = scene_file(options.scene);
        std::string                           error;
        const std::optional<lumi::scene_data> scene =
            lumi::load_scene_file(scene_path, names, error);
        if (!scene) {
            lumi::log_error("Could not load scene: {}", error.c_str());
            return std::nullopt;
        }
        lumi::load_scene(world, *scene);
        lumi::log_info("Loaded scene '{}'", scene_path.string().c_str());
    }
    if (!options.save_scene_path.empty()) {
        std::string error;
        if (!lumi::save_scene_file(options.save_scene_path,
                                   lumi::capture_scene(world), names, error)) {
            lumi::log_error("Could not save scene: {}", error.c_str());
            return std::nullopt;
        }
        lumi::log_info("Saved scene '{}'", options.save_scene_path.c_str());
    }
    load_palettes(asset_store);

    if (!apply_tonemap_options(options, asset_store, renderer->tonemap()))
        return std::nullopt;
    if (options.cascades)
        renderer->shadows().cascade_count = *options.cascades;
    if (options.no_smoke)
        renderer->smoke().enabled = false;
    if (options.view)
        renderer->gbuffer_view() = *options.view;
    renderer->screenshot_overlay() = options.screenshot_ui;

    lumi::log_info("Using GPU driver: {}", backend->get_device_driver());
    return app(options, std::move(*backend), std::move(*overlay),
               std::move(asset_store), std::move(*resources),
               std::move(*renderer), std::move(world), scene_path, *bindings);
}

app::app(const app_options& options, lumi::vulkan_backend&& backend,
         lumi::imgui_overlay&& overlay, lumi::assets&& asset_store,
         lumi::render_resources&& resources, lumi::renderer&& renderer,
         lumi::world&& world, const std::filesystem::path& scene_path,
         const lumi::input::binding_set& bindings)
    : m_options(options),
      m_backend(std::move(backend)),
      m_overlay(std::move(overlay)),
      m_assets(std::move(asset_store)),
      m_resources(std::move(resources)),
      m_renderer(std::move(renderer)),
      m_prefab_browser(lumi::get_prefab_dir()),
      m_scene_editor(lumi::get_scene_dir(), lumi::get_prefab_dir()),
      m_particle_editor(lumi::get_particle_dir()),
      m_play_mode(!starts_in_edit_mode(options)),
      m_world(std::move(world)),
      m_bindings(bindings)
{
    m_profiler_panel.set_window_open(options.profiler);
    m_scene_editor.begin(m_world, scene_path);
}

void app::pump_events()
{
    using lumi::input::app_action;
    using lumi::input::context_bit;
    using lumi::input::input_context;

    lumi::input::input_begin_device_frame(m_devices, m_events);
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        m_overlay.process_event(event);
        lumi::input::input_collect_event(m_devices, m_events, event);
    }
    lumi::input::input_sample_devices(m_devices);

    // Which contexts read input this frame. A focused text field swallows the
    // keyboard, so typing a prefab name walks nobody. The free camera locks
    // the player out: while it flies, gameplay reads nothing, and the keys it
    // consumed stay blocked until released, so leaving it with D held does
    // not walk the player.
    lumi::camera& cam      = m_renderer.view_camera();
    uint32_t      contexts = context_bit(input_context::app);
    if (m_overlay.wants_text_input())
        contexts |= context_bit(input_context::text_entry);
    if (cam.free_mode)
        contexts |= context_bit(input_context::free_camera);
    else if (m_play_mode.running())
        contexts |= context_bit(input_context::gameplay);
    m_app_actions = lumi::input::input_resolve_frame(
        m_tracker, m_bindings, m_devices, m_events, contexts);

    // Acted on after the editor UI, which may use Esc or ask to save first.
    m_quit_asked = lumi::input::app_pressed(m_app_actions, app_action::quit) ||
                   lumi::input::app_pressed(m_app_actions, app_action::back);

    // Between the event pump and the draw, so no command buffer is being
    // recorded when a pipeline is swapped.
    if (lumi::input::app_pressed(m_app_actions, app_action::reload_shaders))
        m_renderer.reload_shaders(m_backend);

    // The camera's keys follow the toggle from the next frame, when its
    // context changes. The mouse mode is re-derived every frame because the
    // checkbox can change mid-flight.
    if (lumi::input::app_pressed(m_app_actions, app_action::toggle_free_camera))
        cam.free_mode = !cam.free_mode;
    const bool capture = lumi::camera_captures_input(cam);
    if (capture != m_mouse_captured) {
        m_mouse_captured = capture;
        m_backend.set_relative_mouse_mode(capture);
    }
}

void app::draw_tools(lumi::camera& cam)
{
    if (!m_overlay.begin_tools())
        return;

    if (m_overlay.begin_tab("View")) {
        m_overlay.draw_gbuffer_view(m_renderer.gbuffer_view());
        m_overlay.draw_camera(cam);
        m_overlay.end_tab();
    }
    if (m_overlay.begin_tab("Look")) {
        m_overlay.draw_pixel_art(m_renderer.pixel_art());
        m_overlay.draw_tonemap(m_renderer.tonemap(), m_assets);
        m_overlay.draw_shadows(m_renderer.shadows(),
                               m_renderer.last_shadow_stats());
        m_overlay.draw_particles(m_renderer.particles());
        m_overlay.draw_smoke(m_renderer.smoke(), m_renderer.last_smoke_stats());
        m_overlay.end_tab();
    }
    if (m_overlay.begin_tab("Scene")) {
        m_light_editor.draw_panel(m_world, cam);
        m_overlay.end_tab();
    }
    if (m_overlay.begin_tab("Prefabs")) {
        m_prefab_browser.draw_panel(m_world, cam, asset_names());
        m_overlay.end_tab();
    }
    if (m_overlay.begin_tab("Particles")) {
        m_particle_editor.draw_panel(m_assets, m_world, cam,
                                     m_renderer.last_particle_stats());
        if (m_particle_editor.take_restart_request())
            m_renderer.clear_particles();
        m_overlay.end_tab();
    }
    if (m_overlay.begin_tab("Profiler")) {
        m_profiler_panel.draw_tab(m_profiler, gpu_info());
        m_overlay.end_tab();
    }
    m_overlay.end_tools();
}

lumi::prefab_asset_names app::asset_names() const
{
    return {m_assets.texture_names(), m_assets.mesh_names(),
            m_assets.particle_effect_names(), m_world.prefabs.names};
}

void app::draw_editors(lumi::camera& cam)
{
    const bool tools_open = m_overlay.tools_visible();

    // The toolbar may switch mode, so it runs before anything reads it this
    // frame; the scene editor just mirrors the result.
    m_play_mode.draw_toolbar(m_world, cam);
    const bool editing = m_play_mode.editing();
    m_scene_editor.set_mode(m_world, editing, m_play_mode.generation());

    // Light icons show in Edit mode, or while playing with the tools open.
    // A light clicked there is the scene editor's selection too.
    const entt::entity selected_before = m_scene_editor.selected();
    m_light_editor.draw(m_world, cam, editing, tools_open || editing,
                        selected_before);
    if (m_light_editor.clicked() != entt::null)
        m_scene_editor.select(m_light_editor.clicked());

    m_scene_editor.draw(m_world, cam, asset_names(), m_light_editor.hovering());
    if (m_scene_editor.windows_visible())
        m_prefab_browser.draw_palette(m_world, asset_names());
    // In Edit the scene editor's gizmo moves what Spawn placed.
    m_prefab_browser.draw(m_world, cam, tools_open && !editing);
    draw_tools(cam);
    m_profiler_panel.draw_window(m_profiler, gpu_info());

    // What one editor did that another follows.
    if (const entt::entity spawned = m_prefab_browser.take_spawned();
        spawned != entt::null)
        m_scene_editor.select(spawned);
    if (m_scene_editor.selected() != selected_before)
        m_light_editor.select(m_world, m_scene_editor.selected());
    if (m_prefab_browser.take_edit_request())
        m_overlay.show_tab("Prefabs");
    if (m_scene_editor.take_prefabs_changed())
        m_prefab_browser.reload(asset_names());
    if (m_scene_editor.take_level_replaced()) {
        // The particles and the Reset point belong to the old level.
        m_renderer.clear_particles();
        m_play_mode.forget_start();
        m_prefab_browser.forget_entities();
        m_light_editor.select(m_world, entt::null);
    }

    // Esc deselects (or closes what has it) before it quits; quitting with
    // unsaved edits asks first.
    const bool quit_pressed =
        lumi::input::app_pressed(m_app_actions, lumi::input::app_action::quit);
    const bool escape_used =
        lumi::input::app_pressed(m_app_actions,
                                 lumi::input::app_action::back) &&
        m_scene_editor.consume_escape();
    if (m_quit_asked && (quit_pressed || !escape_used) &&
        m_scene_editor.request_quit())
        m_running = false;
    if (m_scene_editor.take_quit())
        m_running = false;
}

lumi::profiler_gpu_info app::gpu_info() const
{
    lumi::profiler_gpu_info info;
    info.device            = m_backend.get_device_driver();
    info.frame             = m_backend.last_frame_stats();
    info.memory            = m_backend.memory_stats();
    info.swapchain_images  = m_backend.swapchain_image_count();
    info.present           = m_backend.current_present_mode();
    info.shaders_compiled  = m_backend.shaders_compiled();
    info.shaders_cached    = m_backend.shaders_cached();
    info.validation_errors = m_backend.validation_error_count();
    return info;
}

int app::run()
{
    // --replay: the simulation reads these instead of the keyboard, one per
    // step, and falls back to no input once they run out.
    std::vector<lumi::input::action_frame> replay;
    if (!m_options.replay_path.empty() &&
        !lumi::input::load_input_recording(m_options.replay_path, replay)) {
        lumi::log_error("Could not read input recording '{}'",
                        m_options.replay_path.c_str());
        return 1;
    }
    size_t replay_cursor = 0;

    // --record: every step's input, written out when the run ends. Reserved
    // up front so recording does not reallocate mid-run.
    const bool recording_on = !m_options.record_path.empty();
    std::vector<lumi::input::action_frame> recording;
    if (recording_on)
        recording.reserve(m_options.frame_limit > 0
                              ? m_options.frame_limit * MAX_STEPS_PER_FRAME
                              : DEFAULT_RECORDING_STEPS);

    bench_totals bench;
    uint32_t     frames    = 0;
    int          exit_code = 0;

    uint64_t previous_ticks = lumi::get_ticks_ms();

    // Edit starts with the free camera; Play with the game camera as before.
    m_play_mode.begin(m_world, m_renderer.view_camera());

    // Real time observed but not yet simulated. Whatever is left over after the
    // step loop says how far the current frame falls between two steps.
    float accumulator = 0.0f;

    while (m_running) {
        const auto frame_start = bench_clock::now();
        m_profiler.begin_frame();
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

        {
            const lumi::profiler_scope zone(m_profiler, "Events");
            pump_events();
        }

        // Edit mode freezes the world so a moved entity is not pulled back by
        // gravity; the backlog is dropped so play resumes without a burst.
        // The player only sees input while playing: in Edit, WASD flies the
        // camera instead. Pause (Space) freezes time the same way while
        // staying in Play, and drops presses made meanwhile so a jump pressed
        // while paused does not fire on resume.
        if (lumi::input::app_pressed(m_app_actions,
                                     lumi::input::app_action::pause))
            m_play_mode.toggle_pause();
        if (!m_play_mode.running() && replay.empty()) {
            accumulator = 0.0f;
            lumi::input::input_discard_pending(m_tracker);
        }

        // Emitters run what their effects say; an edit in the Particles tab
        // must reach the simulation before this frame's steps.
        if (m_assets.particle_effects_version() != m_synced_particle_effects) {
            sync_particle_emissions(m_world, m_assets);
            m_synced_particle_effects = m_assets.particle_effects_version();
        }

        // Every system of every step is timed: the profiler shows each one
        // as a zone under Simulate, and --bench sums them.
        lumi::sim_timings step_timings{};
        const double      simulate_begin = m_profiler.elapsed_ms();
        m_profiler.begin_zone("Simulate");
        int steps = 0;
        while (accumulator >= FIXED_DELTA_SECONDS &&
               steps < MAX_STEPS_PER_FRAME) {
            // Taken per step rather than per frame, so a press is seen by
            // exactly one step: the first one to run after it arrived.
            const lumi::input::action_frame step_actions =
                replay.empty() ? lumi::input::input_take_step(m_tracker)
                : replay_cursor < replay.size() ? replay[replay_cursor++]
                                                : lumi::input::action_frame{};
            if (recording_on)
                recording.push_back(step_actions);

            lumi::simulate(m_world, step_actions, FIXED_DELTA_SECONDS,
                           &step_timings);
            accumulator -= FIXED_DELTA_SECONDS;
            ++steps;
        }

        // Reached only when the step cap was hit. Discard the backlog that could
        // not be simulated, so the accumulator cannot grow without bound and
        // alpha below stays within [0, 1).
        if (accumulator >= FIXED_DELTA_SECONDS)
            accumulator = std::fmod(accumulator, FIXED_DELTA_SECONDS);
        m_profiler.end_zone();
        add_system_zones(m_profiler, step_timings, simulate_begin);
        bench.sim.steps += step_timings.steps;
        for (size_t i = 0; i < lumi::MAX_SIM_SYSTEMS; ++i)
            bench.sim.seconds[i] += step_timings.seconds[i];

        // The frame's draw data, built from the world rather than by the
        // renderer: it owns no game logic, so anything that can fill a
        // render_list can be drawn by it. `alpha` interpolates between the last
        // two simulation steps, making motion smooth when the display rate is
        // not a multiple of the fixed step.
        const float alpha         = accumulator / FIXED_DELTA_SECONDS;
        const auto  extract_start = bench_clock::now();
        m_profiler.begin_zone("Extract");
        lumi::extract_render_list(m_world.registry, m_world.bounds,
                                  m_world.environment, alpha, m_render_list);
        m_profiler.end_zone();

        m_renderer.begin_frame(m_backend, m_overlay, m_render_list.focus,
                               m_app_actions, frame_delta_seconds);

        // After the camera is placed, so the gizmos line up with this frame.
        // The in-scene overlays come first because they validate the
        // selections the tools window then shows. Lighting is extracted again
        // afterwards to pick up the editors' changes in this same frame.
        m_profiler.begin_zone("Editor UI");
        lumi::camera& cam = m_renderer.view_camera();
        draw_editors(cam);
        m_profiler.end_zone();
        m_profiler.begin_zone("Extract lights + particles");
        lumi::extract_lighting(m_world.registry, m_world.environment, alpha,
                               m_render_list);

        // Edit mode freezes the simulation, particles included, unless the
        // Particles tab keeps the emitters running so effects can be tuned
        // in place. Positions are snapshotted first, so an emitter dragged
        // by its gizmo does not draw a trail from where it last stood.
        if (m_play_mode.editing() && steps == 0 &&
            m_particle_editor.simulates_in_edit_mode()) {
            const lumi::input::action_frame no_actions{};
            const lumi::step_context step{no_actions, frame_delta_seconds};
            lumi::snapshot_previous_system(m_world, step);
            lumi::particle_emitter_system(m_world, step);
        }
        // The frame's particle spawns, fields and emitter lights, after the
        // lights above (which that call rebuilds).
        lumi::extract_particles(m_world, alpha, m_render_list);
        lumi::clear_particle_spawns(m_world);
        // What the volumetric smoke reacts to: obstacles, blasts, shots.
        lumi::extract_smoke(m_world, alpha, m_render_list);
        lumi::clear_smoke_impulses(m_world);
        m_profiler.end_zone();

        const auto render_start = bench_clock::now();
        bench.extract_seconds += seconds_between(extract_start, render_start);

        const std::string* screenshot =
            last_frame && !m_options.screenshot_path.empty()
                ? &m_options.screenshot_path
                : nullptr;
        m_profiler.begin_zone("Render");
        if (!m_renderer.draw(m_backend, m_overlay, m_resources, m_assets,
                             m_render_list, m_profiler, screenshot))
            exit_code = 2;
        m_profiler.end_zone();

        // Timestamps come back a couple of frames late, once the GPU has
        // finished the frame that recorded them.
        lumi::profiler_frame gpu_frame;
        if (m_backend.take_gpu_frame(gpu_frame))
            m_profiler.add_gpu_frame(gpu_frame);
        m_profiler.end_frame();

        const auto frame_end = bench_clock::now();
        bench.render_seconds += seconds_between(render_start, frame_end);
        bench.frame_seconds += seconds_between(frame_start, frame_end);

        if (last_frame)
            m_running = false;
    }

    if (recording_on) {
        if (lumi::input::save_input_recording(m_options.record_path,
                                              recording)) {
            lumi::log_info("Recorded {} steps to '{}'", recording.size(),
                           m_options.record_path.c_str());
        } else {
            lumi::log_error("Could not write input recording '{}'",
                            m_options.record_path.c_str());
            exit_code = 3;
        }
    }

    if (m_options.bench && frames > 0)
        print_bench(bench, frames, m_profiler);

    // --validate: a run that broke a Vulkan rule fails, even if it drew the
    // right picture on this GPU.
    if (m_options.validate && m_backend.validation_error_count() > 0) {
        lumi::log_error("Vulkan validation reported {} error(s)",
                        m_backend.validation_error_count());
        if (exit_code == 0)
            exit_code = 4;
    }

    return exit_code;
}
