#pragma once

#include <entt/entity/registry.hpp>

#include "render/camera.hpp"
#include "sim/world.hpp"

namespace lumi {

// In-game light editing: a panel (a tab of the tools window) with the scene's
// sun, sky and ambient light and a list of every entity with a light, with
// its settings; an icon over each light that selects it when clicked; and a
// translate gizmo on the selected one.
// Edits the world directly, so the changes are ordinary simulation state.
//
// Like imgui_overlay, this file is allowed to call ImGui (and ImGuizmo)
// directly so that app.cpp does not have to.
class light_editor {
   public:
    // Draws the icons and gizmo over the scene and applies clicks on them to
    // `w`. Call between renderer::begin_frame and renderer::draw, with the
    // camera begin_frame placed, so the icons and gizmo line up, and before
    // draw_panel (this validates the selection the panel relies on).
    // `allow_pick` lets a click select a light while the free camera is on
    // (edit mode); the fixed camera always allows it. While `active` is false
    // (the app passes false while playing with the tools window hidden)
    // nothing is drawn or picked. No gizmo is drawn for a light whose entity
    // is `scene_selected`: the scene editor's gizmo moves that one.
    void draw(world& w, const camera& cam, bool allow_pick, bool active,
              entt::entity scene_selected);

    // The panel's widgets, for the caller's tab: sun, sky, ambient light,
    // the light list and the selected light's settings.
    void draw_panel(world& w, const camera& cam);

    // Whether a light icon was under the mouse in the last draw.
    [[nodiscard]] bool hovering() const { return m_hovering; }

    // The light whose icon was clicked in the last draw, or null, so the
    // scene editor can select its entity too.
    [[nodiscard]] entt::entity clicked() const { return m_clicked; }

    // Follows a selection made elsewhere: selects `entity` when it is a
    // light, else nothing.
    void select(const world& w, entt::entity entity);

   private:
    bool         m_hovering = false;
    entt::entity m_clicked  = entt::null;
    // The light being edited, or null. Re-validated every frame, since
    // gameplay may destroy it.
    entt::entity m_selected = entt::null;
};

}  // namespace lumi
