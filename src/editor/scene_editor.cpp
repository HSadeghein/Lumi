#include "editor/scene_editor.hpp"

#include <algorithm>
#include <limits>

#include <imgui.h>
// ImGuizmo expects imgui.h to be included first.
#include <ImGuizmo.h>

#include "sim/components.hpp"

namespace lumi {

namespace {

// World point under clip-space (x, y) at clip depth z, through the inverse
// view-projection (column-major, like every float4x4 here).
float3 unproject(const float4x4& inverse_view_projection, float x, float y,
                 float z)
{
    const float* m         = inverse_view_projection.m;
    const float  px        = m[0] * x + m[4] * y + m[8] * z + m[12];
    const float  py        = m[1] * x + m[5] * y + m[9] * z + m[13];
    const float  pz        = m[2] * x + m[6] * y + m[10] * z + m[14];
    const float  pw        = m[3] * x + m[7] * y + m[11] * z + m[15];
    const float  inverse_w = pw != 0.0f ? 1.0f / pw : 0.0f;
    return {px * inverse_w, py * inverse_w, pz * inverse_w};
}

// Distance along the ray to the box, or a negative number for a miss. Slab
// test; a ray starting inside the box counts as a hit at 0.
float ray_box_distance(const float3& origin, const float3& direction,
                       const float3& box_min, const float3& box_max)
{
    float near_t = 0.0f;
    float far_t  = std::numeric_limits<float>::max();
    for (int axis = 0; axis < 3; ++axis) {
        const float o  = (&origin.x)[axis];
        const float d  = (&direction.x)[axis];
        const float lo = (&box_min.x)[axis];
        const float hi = (&box_max.x)[axis];
        if (d > -1e-8f && d < 1e-8f) {
            if (o < lo || o > hi)
                return -1.0f;
            continue;
        }
        float t0 = (lo - o) / d;
        float t1 = (hi - o) / d;
        if (t0 > t1)
            std::swap(t0, t1);
        near_t = std::max(near_t, t0);
        far_t  = std::min(far_t, t1);
        if (near_t > far_t)
            return -1.0f;
    }
    return near_t;
}

// The nearest entity with a box under `mouse` (ImGui display pixels), or null.
entt::entity pick_entity(const world& w, const camera& cam, const ImVec2& mouse,
                         const ImVec2& display)
{
    if (display.x <= 0.0f || display.y <= 0.0f)
        return entt::null;

    const float4x4 inverse = cam.view_projection.inverse();
    const float    ndc_x   = mouse.x / display.x * 2.0f - 1.0f;
    const float    ndc_y   = 1.0f - mouse.y / display.y * 2.0f;
    // Two points on the ray; any depth convention gives the same line.
    const float3 near_point = unproject(inverse, ndc_x, ndc_y, 0.0f);
    const float3 far_point  = unproject(inverse, ndc_x, ndc_y, 1.0f);
    const float3 direction  = (far_point - near_point).normalized();

    entt::entity best      = entt::null;
    float        best_dist = std::numeric_limits<float>::max();
    for (const auto& [entity, t] : w.registry.view<const transform>().each()) {
        // Standalone lights have a zero-size transform: not a box to click.
        if (t.size.x <= 0.0f || t.size.y <= 0.0f || t.size.z <= 0.0f)
            continue;
        const float d = ray_box_distance(near_point, direction, t.position,
                                         t.position + t.size);
        if (d >= 0.0f && d < best_dist) {
            best_dist = d;
            best      = entity;
        }
    }
    return best;
}

// Outline of the selected entity's box, so it is clear what is selected.
void draw_selection_box(const camera& cam, const ImVec2& display,
                        const transform& t)
{
    const float* m = cam.view_projection.m;
    ImVec2       screen[8];
    for (int i = 0; i < 8; ++i) {
        const float3 p = t.position + float3{(i & 1) ? t.size.x : 0.0f,
                                             (i & 2) ? t.size.y : 0.0f,
                                             (i & 4) ? t.size.z : 0.0f};
        const float  x = m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12];
        const float  y = m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13];
        const float  w = m[3] * p.x + m[7] * p.y + m[11] * p.z + m[15];
        if (w <= 1e-5f)
            return;
        screen[i] = ImVec2((x / w * 0.5f + 0.5f) * display.x,
                           (0.5f - y / w * 0.5f) * display.y);
    }
    constexpr ImU32 COLOR = IM_COL32(255, 210, 60, 255);
    ImDrawList*     list  = ImGui::GetBackgroundDrawList();
    for (int i = 0; i < 8; ++i)
        for (int bit = 1; bit < 8; bit <<= 1)
            if (!(i & bit))
                list->AddLine(screen[i], screen[i | bit], COLOR, 1.5f);
}

// Translate gizmo at the box centre. Moves previous_transform too, so the
// interpolated draw does not lag behind the edit.
void draw_gizmo(const camera& cam, bool enabled, transform& t,
                previous_transform* previous)
{
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImGuizmo::SetDrawlist(ImGui::GetBackgroundDrawList());
    ImGuizmo::SetRect(0.0f, 0.0f, display.x, display.y);
    ImGuizmo::SetOrthographic(!cam.free_mode);
    ImGuizmo::Enable(enabled);

    const float3 centre = t.position + t.size * 0.5f;
    float4x4     model  = float4x4::identity();
    model.m[12]         = centre.x;
    model.m[13]         = centre.y;
    model.m[14]         = centre.z;

    ImGuizmo::PushID("scene_editor");
    if (ImGuizmo::Manipulate(cam.view.m, cam.projection.m, ImGuizmo::TRANSLATE,
                             ImGuizmo::WORLD, model.m)) {
        t.position += float3{model.m[12], model.m[13], model.m[14]} - centre;
        if (previous)
            previous->position = t.position;
    }
    ImGuizmo::PopID();
}

}  // namespace

void scene_editor::draw_panel()
{
    ImGui::SeparatorText("Edit mode");
    if (m_editing)
        ImGui::TextDisabled("Click an object, drag the arrows");
    else
        ImGui::TextDisabled(
            "Playing. Stop (F5) to edit, Reset (Shift+F5) "
            "to go back to the start");
}

void scene_editor::draw(world& w, const camera& cam, bool light_hovered)
{
    const ImVec2 display = ImGui::GetIO().DisplaySize;

    if (!m_editing) {
        m_selected = entt::null;
        return;
    }

    if (m_selected != entt::null && !(w.registry.valid(m_selected) &&
                                      w.registry.all_of<transform>(m_selected)))
        m_selected = entt::null;

    const bool usable = !camera_captures_input(cam);
    if (m_selected != entt::null) {
        auto& t = w.registry.get<transform>(m_selected);
        draw_selection_box(cam, display, t);
        draw_gizmo(cam, usable, t,
                   w.registry.try_get<previous_transform>(m_selected));
    }

    // After the gizmo, so ImGuizmo already knows whether it is hovered.
    const ImGuiIO& io = ImGui::GetIO();
    if (usable && !light_hovered &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.WantCaptureMouse &&
        !ImGuizmo::IsOver() && !ImGuizmo::IsUsing())
        m_selected = pick_entity(w, cam, io.MousePos, display);
}

}  // namespace lumi
