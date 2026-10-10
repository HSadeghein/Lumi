#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include <entt/entity/registry.hpp>

#include "assets/assets.hpp"
#include "render/camera.hpp"
#include "render/particle_settings.hpp"
#include "sim/world.hpp"

namespace lumi {

// In-game particle effect editing: a panel (the Particles tab of the tools
// window) listing every effect, with a widget for every field of the selected
// one - curve and gradient editors for the tracks - grouped as in the file
// format (assets/particle_effect_io.hpp), each with its help as a tooltip.
//
// Edits go straight into the asset store and mark it changed, so the
// renderer re-bakes the effect and the very next frame shows it; nothing is
// written to disk until Save. Emitters placed from here are ordinary
// entities, removed with "Remove placed".
//
// Like light_editor, this calls ImGui directly so app.cpp does not have to.
class particle_editor {
   public:
    // Effects are saved to and reverted from `dir` (assets/particles).
    explicit particle_editor(std::filesystem::path dir);

    // The panel's widgets, for the caller's tab. `stats` is what the
    // renderer's particle passes did last frame.
    void draw_panel(assets& asset_store, world& w, const camera& cam,
                    const particle_stats& stats);

    // Whether emitters keep spawning in Edit mode, where the simulation is
    // otherwise frozen, so an effect can be tuned where it stands.
    [[nodiscard]] bool simulates_in_edit_mode() const
    {
        return m_simulate_in_edit;
    }

    // True once after "Restart" was pressed: the caller kills every live
    // particle (renderer::clear_particles).
    [[nodiscard]] bool take_restart_request()
    {
        const bool requested = m_restart_requested;
        m_restart_requested  = false;
        return requested;
    }

   private:
    void draw_effect_list(assets& asset_store);
    void draw_file_controls(assets& asset_store);
    void draw_preview_controls(assets& asset_store, world& w,
                               const camera& cam);
    void set_status(std::string message, bool is_error);

    std::filesystem::path m_dir;
    uint32_t              m_selected = 0;
    // Per effect: edited since it was loaded or saved.
    std::vector<bool> m_dirty;
    // Emitters placed from the panel.
    std::vector<entt::entity> m_placed;

    bool        m_simulate_in_edit  = true;
    bool        m_restart_requested = false;
    std::string m_status;
    bool        m_status_is_error = false;
    char        m_new_name[64]    = {};
};

}  // namespace lumi
