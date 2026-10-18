#pragma once

#include <filesystem>
#include <string>

#include <entt/entity/registry.hpp>

#include "editor/scene_command.hpp"
#include "sim/prefab_io.hpp"
#include "sim/world.hpp"

namespace lumi {

// The Inspector window: the selected entity's position and every component
// with editable fields, components added and removed like a prefab's, and
// its link to a prefab - revert to the prefab, write the entity back into the
// prefab's file, or save it as a new prefab. Edits go straight into the world;
// edit_history makes each one undoable.
//
// Like the other editors, this calls ImGui directly.
class entity_inspector {
   public:
    // Draws the window for `selected` (null shows a hint). `prefab_root` is
    // where prefab files live. Returns the command a button asked for, which
    // applies to the selection. Sets `prefabs_changed` when it wrote a
    // prefab file, so the prefab browser can rescan.
    scene_command draw(world& w, entt::entity selected,
                       const prefab_asset_names&    names,
                       const std::filesystem::path& prefab_root,
                       bool&                        prefabs_changed);

   private:
    void draw_prefab_controls(world& w, entt::entity selected,
                              const prefab_asset_names&    names,
                              const std::filesystem::path& prefab_root,
                              bool&                        prefabs_changed);
    void set_status(std::string message, bool is_error);

    // Name typed for "Save as prefab", relative to the prefab root.
    char        m_new_prefab[96] = {};
    std::string m_status;
    bool        m_status_is_error = false;
    // The entity the status is about; it is cleared when the selection moves.
    entt::entity m_status_entity = entt::null;
};

}  // namespace lumi
