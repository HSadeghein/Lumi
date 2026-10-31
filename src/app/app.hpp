#pragma once

#include <filesystem>
#include <optional>

#include "app/app_options.hpp"
#include "assets/assets.hpp"
#include "editor/light_editor.hpp"
#include "editor/particle_editor.hpp"
#include "editor/play_mode.hpp"
#include "editor/prefab_browser.hpp"
#include "editor/profiler_panel.hpp"
#include "editor/scene_editor.hpp"
#include "input/action_tracker.hpp"
#include "input/bindings.hpp"
#include "input/device_state.hpp"
#include "render/imgui_overlay.hpp"
#include "render/render_list.hpp"
#include "render/render_resources.hpp"
#include "render/renderer.hpp"
#include "render/vulkan_backend.hpp"
#include "sim/world.hpp"

// The game: owns every engine object and runs the frame loop that ties them
// together - input, fixed-step simulation, render-list extraction, drawing.
//
// RAII: create() builds each part in dependency order and hands them to the
// constructor; if any step fails, the parts already built are destroyed in
// reverse as create() returns. Rule of zero: members are declared in the
// order they depend on each other, so C++ destroys them in the right order
// (the GPU device in m_backend outlives everything created from it).
class app {
   public:
    [[nodiscard]] static std::optional<app> create(const app_options& options);

    // Runs until the window closes or options.frame_limit is reached. Returns
    // the process exit code: 0, or non-zero when a replay could not be read
    // or a requested screenshot or recording could not be written.
    int run();

   private:
    app(const app_options& options, lumi::vulkan_backend&& backend,
        lumi::imgui_overlay&& overlay, lumi::assets&& asset_store,
        lumi::render_resources&& resources, lumi::renderer&& renderer,
        lumi::world&& world, const std::filesystem::path& scene_path,
        const lumi::input::binding_set& bindings);

    // Reads this frame's events and device state, resolves them into actions
    // for the active contexts, and handles the app actions: shader reload,
    // free camera. Game actions wait in m_tracker for the steps.
    void pump_events();
    // The F1 tools window: one tab per group of panels.
    void draw_tools(lumi::camera& cam);
    // The in-scene editors and their windows, between begin_frame and draw.
    void draw_editors(lumi::camera& cam);
    // How asset and prefab handles are named in files and the editor.
    [[nodiscard]] lumi::prefab_asset_names asset_names() const;
    // What the backend reports for the profiler panel this frame.
    [[nodiscard]] lumi::profiler_gpu_info gpu_info() const;

    app_options m_options;

    // ---- Owners, in dependency order (destroyed bottom to top) -----------
    lumi::vulkan_backend   m_backend;
    lumi::imgui_overlay    m_overlay;
    lumi::assets           m_assets;
    lumi::render_resources m_resources;
    lumi::renderer         m_renderer;
    lumi::light_editor     m_light_editor;
    lumi::prefab_browser   m_prefab_browser;
    lumi::scene_editor     m_scene_editor;
    lumi::particle_editor  m_particle_editor;
    lumi::play_mode        m_play_mode;
    lumi::profiler_panel   m_profiler_panel;

    // CPU zones recorded as the frame runs and GPU zones read back from the
    // timestamp queries; drawn by the profiler panel (F2, or the Profiler
    // tab) and summed up by --bench.
    lumi::profiler m_profiler;

    // The simulation: the entities in the level plus its horizontal bounds.
    // Stepped by lumi::simulate at a fixed rate; the renderer never sees it.
    lumi::world m_world;

    // This frame's draw data, rebuilt from m_world by
    // lumi::extract_render_list after the step loop and before the draw. The
    // only thing the renderer reads, which keeps the two halves independent.
    lumi::render_list m_render_list;

    // The asset store's particle effects version last copied into
    // m_world.particle_emissions; see sync_particle_emissions.
    uint32_t m_synced_particle_effects = UINT32_MAX;

    // Input (docs/input.md): the bindings loaded at startup, the hardware as
    // of this frame, and what it resolved to. The game half waits in
    // m_tracker until a step takes it.
    lumi::input::binding_set     m_bindings;
    lumi::input::device_state    m_devices;
    lumi::input::raw_event_queue m_events;
    lumi::input::action_tracker  m_tracker;
    lumi::input::app_actions     m_app_actions;

    bool m_running = true;
    // The window's close button or Esc this frame: quitting, unless the
    // editor uses the key or asks about unsaved changes first.
    bool m_quit_asked = false;
    // Whether SDL's relative mouse mode is on, to call it only on a change.
    bool m_mouse_captured = false;
};
