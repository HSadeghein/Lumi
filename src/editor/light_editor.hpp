#pragma once

#include <entt/entity/registry.hpp>

#include "render/camera.hpp"
#include "sim/world.hpp"

namespace lumi {

// In-game light editing: a "Lights" window listing every entity with a light,
// with its settings and the scene's ambient light; an icon over each light
// that selects it when clicked; and a translate gizmo on the selected one.
// Edits the world directly, so the changes are ordinary simulation state.
//
// Like imgui_overlay, this file is allowed to call ImGui (and ImGuizmo)
// directly so that app.cpp does not have to.
class light_editor {
   public:
    // Builds this frame's editor UI and applies whatever the user did to
    // `w`. Call between renderer::begin_frame and renderer::draw, with the
    // camera begin_frame placed, so the icons and gizmo line up.
    void draw(world& w, const camera& cam);

   private:
    // The light being edited, or null. Re-validated every frame, since
    // gameplay may destroy it.
    entt::entity m_selected = entt::null;
};

}  // namespace lumi
