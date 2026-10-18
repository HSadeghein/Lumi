#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <entt/entity/registry.hpp>

#include "editor/scene_command.hpp"
#include "sim/prefab_io.hpp"
#include "sim/world.hpp"

namespace lumi {

// The Hierarchy window: every entity in the scene as a tree, grouped under
// the prefab it came from (or, for entities from no prefab, under its kind:
// lights, particle emitters, ...). Each entity opens into its components and
// each component into its field values, written as a scene file would hold
// them. A filter box narrows the list by name.
//
// Clicking selects, double-clicking frames the entity in the free camera,
// right-clicking offers the scene editor's commands, and an entity can be
// dragged onto the Prefabs window to become a prefab. A prefab dropped on
// the window is placed at the centre of the view.
//
// Like the other editors, this calls ImGui directly. Its row list is rebuilt
// every frame into reused storage, so drawing it does not allocate once the
// scene stops growing.
class scene_hierarchy {
   public:
    // Draws the window. `selected` is read and written: a click selects, and
    // a selection made elsewhere is scrolled into view. Returns the command
    // the user picked this frame (from the context menu or a double-click),
    // which applies to `selected`, and sets `dropped_prefab` to the library
    // name of a prefab dropped on the window.
    scene_command draw(const world& w, entt::entity& selected,
                       const prefab_asset_names& names,
                       std::string&              dropped_prefab);

   private:
    // One entity and the group it is listed under: see group_of.
    struct row {
        uint32_t     group  = 0;
        entt::entity entity = entt::null;
    };

    // Rebuilds m_rows from `w`, filtered and sorted by group then by id.
    void collect(const world& w, const prefab_asset_names& names);

    std::vector<row> m_rows;
    char             m_filter[64] = {};
    // The selection last scrolled into view, so a selection made in the
    // scene is shown once rather than pinned every frame.
    entt::entity m_revealed = entt::null;
    // Reused to format field values.
    std::string m_value_text;
};

}  // namespace lumi
