#pragma once

#include <entt/entity/registry.hpp>

#include "render/camera.hpp"
#include "sim/world.hpp"

namespace lumi {

// Edit mode: click any entity with a box in the scene to select it, then drag
// its translate gizmo to move it. Edit mode is on exactly while play_mode is
// not playing; the simulation is frozen then, so gravity and gameplay do not
// fight the edit. Meant for the free camera, but works with the fixed one too.
//
// Like light_editor, this file may call ImGui and ImGuizmo directly.
class scene_editor {
   public:
    // Draws the selection box and gizmo and applies the user's moves to `w`.
    // Call after light_editor::draw, passing whether that editor has a light
    // under the mouse so a click on a light icon is not also an entity pick.
    // Works with the tools window hidden, so edit mode can be used with a
    // clear screen.
    void draw(world& w, const camera& cam, bool light_hovered);

    // A note for the caller's tab: edit mode follows the Play/Stop toolbar.
    void draw_panel();

    // Turns picking and the gizmo on or off; the app mirrors play_mode into
    // this every frame.
    void               set_editing(bool editing) { m_editing = editing; }
    [[nodiscard]] bool editing() const { return m_editing; }

   private:
    bool m_editing = false;
    // The entity being moved, or null. Re-validated every frame.
    entt::entity m_selected = entt::null;
};

}  // namespace lumi
